/* MD5 models read again when their files change: model_reload.h, docs/model-reload.md. */
#include "quakedef.h"
#include "model_reload.h"
#include "static_models.h"
#include "radiance_alias.h"
#include "radiance_runtime.h"
#include "openpbr.h"
#include "editor.h"
#include <sys/stat.h>

extern qmodel_t mod_known[];
extern int		mod_numknown;

/* On unless turned off: a model exported over one in the game is seen there. */
static cvar_t model_hotreload = {"model_hotreload", "1", CVAR_ARCHIVE};

/* How often the files are looked at, and how long what changed must be left alone before the model is read: a tool
 * that writes a model's files one after another, or a file a piece at a time, has finished by then. A file read while
 * it is still being written will not load, and the model is kept as it was until the files change again. */
#define MR_POLL_SECONDS	 0.25
#define MR_QUIET_SECONDS 0.5

typedef struct
{
	qboolean exists;
	int64_t	 size, mtime_ns;
	uint64_t inode; /* a file put in another's place by renaming is another file, whatever its time */
} mr_stamp_t;

typedef struct
{
	char	   path[MAX_OSPATH]; /* the operating system's */
	int		   material;		 /* the OpenPBR material this is a file of; 0 for the model's own files */
	mr_stamp_t loaded, seen;	 /* as it was when the model was read, and when it was last looked at */
} mr_file_t;

typedef struct
{
	qmodel_t   *model;
	char		name[MAX_QPATH];
	const void *header; /* the MD5 surfaces it is watched for: a reading of the model by anything else is noticed */
	mr_file_t  *files;
	int			count, capacity;
	double		quiet_since; /* when one of its files last changed */
} mr_watch_t;

static mr_watch_t *watches;
static int		   num_watches, watch_capacity;
static double	   next_poll;
static uint32_t	   last_placed; /* placements whose collision the last reading made again */

static void MR_Stamp (const char *path, mr_stamp_t *stamp)
{
	memset (stamp, 0, sizeof (*stamp));
#ifdef _WIN32
	struct _stat64 info;
	if (_stat64 (path, &info) != 0 || !(info.st_mode & _S_IFREG))
		return;
	stamp->mtime_ns = (int64_t)info.st_mtime * 1000000000;
#else
	struct stat info;
	if (stat (path, &info) != 0 || !S_ISREG (info.st_mode))
		return;
#ifdef __APPLE__
	stamp->mtime_ns = (int64_t)info.st_mtimespec.tv_sec * 1000000000 + info.st_mtimespec.tv_nsec;
#else
	stamp->mtime_ns = (int64_t)info.st_mtim.tv_sec * 1000000000 + info.st_mtim.tv_nsec;
#endif
	stamp->inode = (uint64_t)info.st_ino;
#endif
	stamp->exists = true;
	stamp->size = (int64_t)info.st_size;
}

static qboolean MR_Same (const mr_stamp_t *a, const mr_stamp_t *b)
{
	if (a->exists != b->exists)
		return false;
	return !a->exists || (a->size == b->size && a->mtime_ns == b->mtime_ns && a->inode == b->inode);
}

/* The .md5mesh or .mdx of a model: itself, or the .md5mesh that stands in for an .mdl. */
static void MR_MeshName (const qmodel_t *mod, char *mesh, size_t size)
{
	if (!q_strcasecmp (COM_FileGetExtension (mod->name), "md5mesh") || !q_strcasecmp (COM_FileGetExtension (mod->name), "mdx"))
	{
		q_strlcpy (mesh, mod->name, size);
		return;
	}
	COM_StripExtension (mod->name, mesh, size);
	COM_AddExtension (mesh, ".md5mesh", size);
}

static qboolean MR_Watchable (const qmodel_t *mod)
{
	return mod->name[0] && mod->name[0] != '*' && !mod->needload && mod->type == mod_alias && mod->extradata[PV_MD5];
}

static mr_watch_t *MR_Find (const qmodel_t *mod)
{
	for (int i = 0; i < num_watches; ++i)
		if (watches[i].model == mod)
			return &watches[i];
	return NULL;
}

/* ---- What is watched for a model ---- */

static void MR_AddFile (mr_watch_t *w, const char *path, int material)
{
	for (int i = 0; i < w->count; ++i)
		if (w->files[i].material == material && !strcmp (w->files[i].path, path))
			return;
	if (w->count == w->capacity)
	{
		const int capacity = w->capacity ? w->capacity * 2 : 8;
		mr_file_t *files = (mr_file_t *)realloc (w->files, (size_t)capacity * sizeof (*files));
		if (!files)
			return;
		w->files = files;
		w->capacity = capacity;
	}
	mr_file_t *file = &w->files[w->count++];
	memset (file, 0, sizeof (*file));
	q_strlcpy (file->path, path, sizeof (file->path));
	file->material = material;
	MR_Stamp (path, &file->loaded);
	file->seen = file->loaded;
}

typedef struct
{
	mr_watch_t *watch;
	const char *dir; /* the game directory the model is in */
	int			material;
} mr_adding_t;

/* A game file where it is, or for one that is not there, where it would be beside the model: an .md5anim written
 * later is seen. One in a pak does not change. */
static void MR_AddGameFile (mr_adding_t *adding, const char *game_path)
{
	char path[MAX_OSPATH];
	if (COM_FileOSPath (game_path, path, sizeof (path)))
		MR_AddFile (adding->watch, path, adding->material);
	else if (adding->dir[0] && !COM_FileExists (game_path, NULL))
	{
		q_snprintf (path, sizeof (path), "%s/%s", adding->dir, game_path);
		MR_AddFile (adding->watch, path, adding->material);
	}
}

/* A picture by the name it was loaded under, which has no extension: the file the image loader takes for it. */
static void MR_AddPicture (mr_adding_t *adding, const char *name)
{
	char file[MAX_OSPATH];
	if (Image_FindFile (name, 0, file, sizeof (file)))
		MR_AddGameFile (adding, file);
	else if (COM_FileExists (name, NULL)) /* named with its extension */
		MR_AddGameFile (adding, name);
}

static void MR_MaterialFile (const char *path, qboolean picture, void *user)
{
	if (picture)
		MR_AddPicture ((mr_adding_t *)user, path);
	else
		MR_AddGameFile ((mr_adding_t *)user, path);
}

static void MR_Build (mr_watch_t *w, qmodel_t *mod)
{
	w->count = 0;
	w->model = mod;
	q_strlcpy (w->name, mod->name, sizeof (w->name));
	w->header = mod->extradata[PV_MD5];
	w->quiet_since = 0;
	char mesh[MAX_QPATH], stem[MAX_QPATH], anim[MAX_QPATH], path[MAX_OSPATH], dir[MAX_OSPATH] = "";
	MR_MeshName (mod, mesh, sizeof (mesh));
	if (!COM_FileOSPath (mesh, path, sizeof (path)))
		return; /* in a pak: it does not change */
	const size_t length = strlen (path), game = strlen (mesh);
	if (length > game + 1)
	{
		memcpy (dir, path, length - game - 1);
		dir[length - game - 1] = 0;
	}
	mr_adding_t adding = {w, dir, 0};
	MR_AddFile (w, path, 0);
	COM_StripExtension (mesh, stem, sizeof (stem));
	q_snprintf (anim, sizeof (anim), "%s.md5anim", stem);
	MR_AddGameFile (&adding, anim);
	/* Its pictures and materials, from what was loaded for it; a server with no screen loads none */
	for (const aliashdr_t *surface = (const aliashdr_t *)mod->extradata[PV_MD5]; surface; surface = surface->nextsurface)
		for (int skin = 0; skin < surface->numskins && skin < MAX_SKINS; ++skin)
			for (int frame = 0; frame < MAX_FRAMEGROUPS; ++frame)
				for (int kind = 0; kind < 2; ++kind)
				{
					const gltexture_t *texture = kind ? surface->fbtextures[skin][frame] : surface->gltextures[skin][frame];
					qboolean		   again = !texture || !texture->source_file[0];
					for (int before = 0; before < frame && !again; ++before) /* a skin's frames are mostly its first */
						again = texture == (kind ? surface->fbtextures[skin][before] : surface->gltextures[skin][before]);
					if (again)
						continue;
					adding.material = 0;
					MR_AddPicture (&adding, texture->source_file);
					if (texture->openpbr)
					{
						adding.material = texture->openpbr;
						OpenPBR_MaterialFiles (texture->openpbr, MR_MaterialFile, &adding);
					}
				}
}

/* The watches follow the table of models: what left it is dropped, what was read again by anything else (the model
 * editor, a character's build, r_enhancedmodels) is watched again as it is now, and what is new is watched. */
static void MR_Sync (void)
{
	for (int i = 0; i < num_watches;)
	{
		mr_watch_t	  *w = &watches[i];
		const qboolean known =
			w->model >= mod_known && w->model < mod_known + mod_numknown && !strcmp (w->model->name, w->name) && MR_Watchable (w->model);
		if (!known)
		{
			free (w->files);
			watches[i] = watches[--num_watches];
			continue;
		}
		if (w->header != w->model->extradata[PV_MD5])
			MR_Build (w, w->model);
		++i;
	}
	static byte watched[MAX_MODELS];
	memset (watched, 0, sizeof (watched));
	for (int i = 0; i < num_watches; ++i)
		watched[watches[i].model - mod_known] = 1;
	for (int i = 0; i < mod_numknown; ++i)
	{
		if (watched[i] || !MR_Watchable (&mod_known[i]))
			continue;
		if (num_watches == watch_capacity)
		{
			const int	capacity = watch_capacity ? watch_capacity * 2 : 32;
			mr_watch_t *grown = (mr_watch_t *)realloc (watches, (size_t)capacity * sizeof (*grown));
			if (!grown)
				return;
			watches = grown;
			watch_capacity = capacity;
		}
		mr_watch_t *w = &watches[num_watches++];
		memset (w, 0, sizeof (*w));
		MR_Build (w, &mod_known[i]);
	}
}

/* ---- Where a model is placed in a compiled map ---- */

/* The maps in play: the client's and the server's, which are one on a listen server. */
static int MR_Worlds (qmodel_t *worlds[2])
{
	int count = 0;
	if (cl.worldmodel && cl.worldmodel->static_models)
		worlds[count++] = cl.worldmodel;
	if (sv.active && sv.qcvm.worldmodel && sv.qcvm.worldmodel != cl.worldmodel && sv.qcvm.worldmodel->static_models)
		worlds[count++] = sv.qcvm.worldmodel;
	return count;
}

/* The surfaces a compiled placement names: the model of the very kind its file is (Mod_Extradata_Exact). */
static const aliashdr_t *MR_ExactSurfaces (const qmodel_t *mod)
{
	const char *extension = COM_FileGetExtension (mod->name);
	if (!q_strcasecmp (extension, "md5mesh") || !q_strcasecmp (extension, "mdx"))
		return (const aliashdr_t *)mod->extradata[PV_MD5];
	if (!q_strcasecmp (extension, "md3"))
		return (const aliashdr_t *)mod->extradata[PV_QUAKE3];
	return (const aliashdr_t *)mod->extradata[PV_QUAKE1];
}

static uint32_t MR_PlacedTriangles (const aliashdr_t *surfaces)
{
	uint32_t triangles = 0;
	for (const aliashdr_t *surface = surfaces; surface; surface = surface->nextsurface)
		triangles += RCAlias_TriangleCount (surface->radiance_mesh);
	return triangles;
}

/* A model placed in a compiled map is drawn from its first frame and collides as its shape is there: the new one must
 * have what that asks for, or the map would lose it. */
static qboolean MR_FitsPlacements (const qmodel_t *mod, const qmodel_t *fresh, char *why, size_t why_size)
{
	qmodel_t *worlds[2];
	const int count = MR_Worlds (worlds);
	for (int w = 0; w < count; ++w)
	{
		const qsm_data_t *data = worlds[w]->static_models;
		for (uint32_t i = 0; i < data->instance_count; ++i)
		{
			const qsm_instance_t *instance = &data->instances[i];
			if (strcmp (instance->model, mod->name))
				continue;
			const aliashdr_t *surfaces = MR_ExactSurfaces (fresh);
			if (!surfaces)
			{
				q_snprintf (why, why_size, "it is a static model in the compiled map, and it is no longer a model of the kind its file is");
				return false;
			}
			for (const aliashdr_t *surface = surfaces; surface; surface = surface->nextsurface)
			{
				if (surface->numframes != 1 || surface->numposes != 1)
				{
					q_snprintf (
						why, why_size, "it is a static model in the compiled map, which has one frame, and it has %d now; compile the map again to use it",
						surface->numframes);
					return false;
				}
				if (!surface->radiance_mesh || surface->numindexes <= 0 || surface->numindexes % 3)
				{
					q_snprintf (why, why_size, "it is a static model in the compiled map, and its shape could not be kept for its collision");
					return false;
				}
				if (!isDedicated && (surface->numskins < 1 || instance->skin >= (uint32_t)surface->numskins))
				{
					q_snprintf (
						why, why_size, "it is a static model in the compiled map with skin %u, which it does not have now; compile the map again to use it",
						instance->skin);
					return false;
				}
			}
			const uint32_t triangles = MR_PlacedTriangles (surfaces);
			if (!triangles || triangles > QSM_MAX_TRIANGLES - data->triangle_count)
			{
				q_snprintf (why, why_size, "it is a static model in the compiled map, and its shape is too big for the map's collision");
				return false;
			}
		}
	}
	return true;
}

/* The world-space triangles of one placement of the model as it is now, appended. */
static qboolean MR_PlaceTriangles (const qsm_instance_t *instance, uint32_t index, const aliashdr_t *surfaces, qsm_triangle_t **triangles,
	uint32_t *count, uint32_t *capacity)
{
	float  matrix[16];
	vec3_t origin, angles;
	IdentityMatrix (matrix);
	VectorCopy (instance->origin, origin);
	VectorCopy (instance->angles, angles);
	R_RotateForEntityScale (matrix, origin, angles, instance->modelscale);
	rc_scene_t scene;
	RCScene_Init (&scene);
	uint32_t surface_index = 0;
	qboolean placed = true;
	for (const aliashdr_t *surface = surfaces; surface && placed; surface = surface->nextsurface, ++surface_index)
		placed = RCAlias_Append (&scene, surface->radiance_mesh, 0, 0, 0, matrix, 0, 0, surface_index, index);
	if (placed && *count + scene.triangle_count > *capacity)
	{
		uint32_t wanted = *capacity ? *capacity : 1024;
		while (wanted < *count + scene.triangle_count)
			wanted *= 2;
		qsm_triangle_t *grown = (qsm_triangle_t *)realloc (*triangles, (size_t)wanted * sizeof (*grown));
		if (grown)
		{
			*triangles = grown;
			*capacity = wanted;
		}
		else
			placed = false;
	}
	for (uint32_t t = 0; placed && t < scene.triangle_count; ++t)
		for (int v = 0; v < 3; ++v)
			memcpy ((*triangles)[*count + t].position[v], scene.triangles[t].position[v], 3 * sizeof (float));
	if (placed)
		*count += scene.triangle_count;
	RCScene_Clear (&scene);
	return placed;
}

/* The map's compiled collision made again where it has the model: each of its placements from the new shape, the
 * others as they were. The client's static entities of the map are pointed at the new placements. */
static uint32_t MR_RebuildPlacements (qmodel_t *world, const qmodel_t *mod)
{
	qsm_data_t	   *old = world->static_models;
	uint32_t		placed = 0;
	const aliashdr_t *surfaces = MR_ExactSurfaces (mod);
	for (uint32_t i = 0; i < old->instance_count; ++i)
		placed += !strcmp (old->instances[i].model, mod->name);
	if (!placed || !surfaces)
		return 0;
	qsm_data_t *next = (qsm_data_t *)calloc (1, sizeof (*next));
	qsm_triangle_t *triangles = NULL;
	uint32_t		count = 0, capacity = 0;
	char			error[256] = "";
	qboolean		made = next && (next->instances = (qsm_instance_t *)malloc ((size_t)old->instance_count * sizeof (*next->instances)));
	for (uint32_t i = 0; made && i < old->instance_count; ++i)
	{
		qsm_instance_t *instance = &next->instances[i];
		*instance = old->instances[i];
		const uint32_t first = count;
		if (!strcmp (instance->model, mod->name))
			made = MR_PlaceTriangles (instance, i, surfaces, &triangles, &count, &capacity);
		else
		{
			uint32_t wanted = capacity ? capacity : 1024;
			while (wanted < count + instance->triangle_count)
				wanted *= 2;
			if (wanted != capacity)
			{
				qsm_triangle_t *grown = (qsm_triangle_t *)realloc (triangles, (size_t)wanted * sizeof (*grown));
				made = grown != NULL;
				if (grown)
				{
					triangles = grown;
					capacity = wanted;
				}
			}
			if (made)
			{
				memcpy (triangles + count, old->triangles + old->instances[i].first_triangle, (size_t)instance->triangle_count * sizeof (*triangles));
				count += instance->triangle_count;
			}
		}
		instance->first_triangle = first;
		instance->triangle_count = count - first;
		made = made && instance->triangle_count > 0;
	}
	if (made)
	{
		next->instance_count = old->instance_count;
		next->triangles = triangles;
		next->triangle_count = count;
		triangles = NULL;
		made = QSM_BuildCollision (next, error, sizeof (error));
	}
	if (!made)
	{
		free (triangles);
		if (next)
		{
			QSM_Free (next);
			free (next);
		}
		Con_Warning ("%s: its collision in %s stays as the map was compiled with it%s%s\n", mod->name, world->name, error[0] ? ": " : "", error);
		return 0;
	}
	if (world == cl.worldmodel)
		for (int e = 0; e < cl.num_statics; ++e)
		{
			entity_t *entity = cl.static_entities[e];
			if (!entity->compiled_instance || entity->compiled_instance_index >= next->instance_count)
				continue;
			const qsm_instance_t *instance = &next->instances[entity->compiled_instance_index];
			entity->compiled_instance = instance;
			if (strcmp (instance->model, mod->name))
				continue;
			for (uint32_t t = 0; t < instance->triangle_count; ++t)
				for (int v = 0; v < 3; ++v)
					for (int a = 0; a < 3; ++a)
					{
						const float coordinate = next->triangles[instance->first_triangle + t].position[v][a];
						if (!t && !v)
							entity->compiled_mins[a] = entity->compiled_maxs[a] = coordinate;
						else
						{
							entity->compiled_mins[a] = q_min (entity->compiled_mins[a], coordinate);
							entity->compiled_maxs[a] = q_max (entity->compiled_maxs[a], coordinate);
						}
					}
		}
	/* A new one at another place: what keeps the old one's address (the map on the Tab key) makes its own again */
	world->static_models = next;
	QSM_Free (old);
	free (old);
	return placed;
}

/* ---- Reading a model again ---- */

qboolean ModelReload_Model (qmodel_t *mod, char *why, size_t why_size)
{
	char	  reason[256] = "";
	last_placed = 0;
	qmodel_t *fresh = Mod_LoadAgain (mod, reason, sizeof (reason));
	if (fresh && !MR_FitsPlacements (mod, fresh, reason, sizeof (reason)))
	{
		Mod_DiscardLoaded (fresh);
		fresh = NULL;
	}
	if (!fresh)
	{
		if (why && why_size)
			q_strlcpy (why, reason, why_size);
		return false;
	}
	Mod_ReplaceWith (mod, fresh);

	qmodel_t *worlds[2];
	const int count = MR_Worlds (worlds);
	uint32_t  placed = 0;
	qboolean  client_world = false;
	for (int w = 0; w < count; ++w)
	{
		const uint32_t here = MR_RebuildPlacements (worlds[w], mod);
		placed = q_max (placed, here);
		client_world |= here && worlds[w] == cl.worldmodel;
	}
	last_placed = placed;
	if (client_world && !isDedicated)
	{
		R_RebuildAllEfrags ();
		R_RadianceFrameNewMap (); /* its compiled triangles are the map's own, made again with the map's */
	}
	if (!isDedicated)
		Editor_ModelsChanged ();
	mr_watch_t *w = MR_Find (mod);
	if (w)
		MR_Build (w, mod);
	return true;
}

/* What the model is now, in words and numbers: "2 surfaces, 120 triangles, ..." */
static void MR_Describe (const qmodel_t *mod, char *out, size_t size)
{
	const aliashdr_t *surfaces = mod->extradata[PV_MD5] ? (const aliashdr_t *)mod->extradata[PV_MD5] : MR_ExactSurfaces (mod);
	int				  count = 0, triangles = 0, vertices = 0;
	for (const aliashdr_t *surface = surfaces; surface; surface = surface->nextsurface)
	{
		++count;
		triangles += surface->numtris;
		vertices += surface->numverts;
	}
	q_snprintf (out, size, "%d surface%s, %d triangles, %d vertices, %d joint%s, %d frame%s, %d skin%s, mins (%g %g %g) maxs (%g %g %g)", count,
		count == 1 ? "" : "s", triangles, vertices, surfaces ? surfaces->numjoints : 0, surfaces && surfaces->numjoints == 1 ? "" : "s",
		surfaces ? surfaces->numframes : 0, surfaces && surfaces->numframes == 1 ? "" : "s", surfaces ? surfaces->numskins : 0,
		surfaces && surfaces->numskins == 1 ? "" : "s", mod->mins[0], mod->mins[1], mod->mins[2], mod->maxs[0], mod->maxs[1], mod->maxs[2]);
}

static void MR_Report (qmodel_t *mod, qboolean reloaded, const char *why)
{
	char description[256];
	if (reloaded)
	{
		MR_Describe (mod, description, sizeof (description));
		Con_Printf ("Reloaded %s: %s\n", mod->name, description);
		if (last_placed)
			Con_Printf ("Remade the collision of %u placement%s of %s\n", last_placed, last_placed == 1 ? "" : "s", mod->name);
	}
	else
		Con_Warning ("Kept %s as it was: %s\n", mod->name, why);
}

/* The files of a model changed and have been left alone: the materials among them read again, then the model when
 * any of its own files is among them. */
static void MR_Apply (mr_watch_t *w)
{
	int		 materials[64], num_materials = 0, reloaded = 0;
	qboolean own = false;
	for (int i = 0; i < w->count; ++i)
	{
		mr_file_t *file = &w->files[i];
		if (MR_Same (&file->seen, &file->loaded))
			continue;
		if (!file->material)
			own = true;
		else
		{
			int known = 0;
			while (known < num_materials && materials[known] != file->material)
				++known;
			if (known == num_materials && num_materials < (int)countof (materials))
				materials[num_materials++] = file->material;
		}
		file->loaded = file->seen; /* what was read, or tried: not tried again until it changes again */
	}
	for (int i = 0; i < num_materials; ++i)
		reloaded += OpenPBR_ReloadMaterial (materials[i]) ? 1 : 0;
	if (reloaded)
		Con_Printf ("Reloaded %d material%s of %s\n", reloaded, reloaded == 1 ? "" : "s", w->model->name);
	if (!own)
		return;
	char	  why[256] = "";
	qmodel_t *mod = w->model; /* w is made again by a reading that works */
	MR_Report (mod, ModelReload_Model (mod, why, sizeof (why)), why);
}

void ModelReload_Frame (void)
{
	if (!model_hotreload.value)
		return;
	const double now = Sys_DoubleTime ();
	if (now < next_poll)
		return;
	next_poll = now + MR_POLL_SECONDS;
	MR_Sync ();
	for (int i = 0; i < num_watches; ++i)
	{
		mr_watch_t *w = &watches[i];
		qboolean	moving = false, changed = false;
		for (int j = 0; j < w->count; ++j)
		{
			mr_file_t *file = &w->files[j];
			mr_stamp_t stamp;
			MR_Stamp (file->path, &stamp);
			if (!MR_Same (&stamp, &file->seen))
			{
				file->seen = stamp;
				moving = true;
			}
			changed |= !MR_Same (&file->seen, &file->loaded);
		}
		if (moving)
			w->quiet_since = now;
		if (changed && now - w->quiet_since >= MR_QUIET_SECONDS)
			MR_Apply (w);
	}
}

/* ---- Console ---- */

/* model_reload [model ...]: read them again now, or with none named, every MD5 model loaded from a file of its own. */
static void MR_Reload_f (void)
{
	MR_Sync ();
	if (Cmd_Argc () < 2)
	{
		if (!num_watches)
			Con_Printf ("No MD5 model is loaded from a file of its own\n");
		/* by name: a reading changes the watches */
		const int count = num_watches;
		char	(*names)[MAX_QPATH] = count ? (char (*)[MAX_QPATH])malloc ((size_t)count * MAX_QPATH) : NULL;
		for (int i = 0; names && i < count; ++i)
			q_strlcpy (names[i], watches[i].name, MAX_QPATH);
		for (int i = 0; names && i < count; ++i)
		{
			for (int m = 0; m < mod_numknown; ++m)
				if (!strcmp (mod_known[m].name, names[i]) && MR_Watchable (&mod_known[m]))
				{
					char why[256] = "";
					MR_Report (&mod_known[m], ModelReload_Model (&mod_known[m], why, sizeof (why)), why);
					break;
				}
		}
		free (names);
		return;
	}
	for (int arg = 1; arg < Cmd_Argc (); ++arg)
	{
		const char *name = Cmd_Argv (arg);
		qmodel_t   *mod = NULL;
		for (int m = 0; m < mod_numknown && !mod; ++m)
			if (!strcmp (mod_known[m].name, name))
				mod = &mod_known[m];
		if (!mod || mod->needload)
		{
			Con_Printf ("%s is not loaded: it is read as it is when it is first wanted\n", name);
			continue;
		}
		char why[256] = "";
		MR_Report (mod, ModelReload_Model (mod, why, sizeof (why)), why);
	}
}

/* model_info <model>: what it is as it is loaded now, loading it if it is not. */
static void MR_Info_f (void)
{
	if (Cmd_Argc () != 2)
	{
		Con_Printf ("model_info <model>\n");
		return;
	}
	qmodel_t *mod = Mod_ForName (Cmd_Argv (1), false);
	if (!mod || mod->needload || mod->type != mod_alias)
	{
		Con_Printf ("%s is not a model of triangles that loads\n", Cmd_Argv (1));
		return;
	}
	char description[256];
	MR_Describe (mod, description, sizeof (description));
	mr_watch_t *w = MR_Find (mod);
	Con_Printf ("Model %s: %s\n", mod->name, description);
	if (w)
		Con_Printf ("  %d file%s watched\n", w->count, w->count == 1 ? "" : "s");
}

void ModelReload_Init (void)
{
	Cvar_RegisterVariable (&model_hotreload);
	Cmd_AddCommand ("model_reload", MR_Reload_f);
	Cmd_AddCommand ("model_info", MR_Info_f);
}
