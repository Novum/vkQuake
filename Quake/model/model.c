/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2010-2014 QuakeSpasm developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// models.c -- model loading and caching

// models are the only shared resource between a client and server running
// on the same machine.

#include "quakedef.h"
#include "load.h"

static qmodel_t *Mod_LoadModel (qmodel_t *mod, qboolean crash);
static void		 Mod_FreeModelMemory (qmodel_t *mod);

cvar_t external_ents = {"external_ents", "1", CVAR_ARCHIVE_GAME};
cvar_t external_vis = {"external_vis", "1", CVAR_ARCHIVE_GAME};

// wad_external_textures = 1 enable loading of external WAD textures, 0 to forbid it for debug purposes.
cvar_t wad_external_textures = {"wad_external_textures", "1", CVAR_NONE};

// mdl_external_textures = 1 enable loading of external MDL textures, 0 to forbid it for debug purposes.
cvar_t mdl_external_textures = {"mdl_external_textures", "1", CVAR_NONE};

// r_allow_replacement_md5models = 1 allow loading of MD5 replacement models if available, 0 to forbid it for debug purposes.
cvar_t r_allow_replacement_md5models = {"r_allow_replacement_md5models", "1", CVAR_NONE};

// r_allow_replacement_md3models = 1 allow loading of MD3 replacement models if available, 0 to forbid it for debug purposes.
cvar_t r_allow_replacement_md3models = {"r_allow_replacement_md3models", "1", CVAR_NONE};

cvar_t r_enhancedmodels = {"r_enhancedmodels", "1", CVAR_ARCHIVE_GAME}; // controlled in Menu with Models: enhanced (1) / classic (0)

static byte *mod_novis;
static int	 mod_novis_capacity;

static byte *mod_decompressed;
static int	 mod_decompressed_capacity;

static hash_map_t *mod_by_name;
qmodel_t mod_known[MAX_MODELS];
int		 mod_numknown;

texture_t *r_notexture_mip;	 // johnfitz -- moved here from r_main.c
texture_t *r_notexture_mip2; // johnfitz -- used for non-lightmapped surfs with a missing texture

/*
===============
Mod_RefreshSkins_f
===============
*/
void Mod_RefreshSkins_f (cvar_t *var)
{
	for (int i = 0; i < cl.maxclients; ++i)
		R_TranslateNewPlayerSkin (i);
}

/*
===============
Mod_EnhancedModels_f
===============
*/
static void Mod_EnhancedModels_f (cvar_t *var)
{
	int		  i;
	qmodel_t *mod;

	R_FreeAllEntityBLASes ();

	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (mod->type != mod_alias)
			continue;

		for (int j = 0; j < PV_SIZE; ++j)
			GLMesh_DeleteMeshBuffers ((aliashdr_t *)mod->extradata[j]);
		Mod_FreeModelMemory (mod);
		mod->needload = true;
	}

	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (mod->type == mod_alias)
			Mod_LoadModel (mod, false);
	}

	Mod_RefreshSkins_f (var);
	R_RebuildAllEfrags ();
	InvalidateTraceLineCache ();
}

/*
===============
Mod_Init
===============
*/
void Mod_Init (void)
{
	mod_by_name = HashMap_Create (const char *, qmodel_t *, &HashStr, &HashStrCmp);
	Cvar_RegisterVariable (&external_vis);
	Cvar_RegisterVariable (&external_ents);
	Cvar_RegisterVariable (&wad_external_textures);
	Cvar_RegisterVariable (&mdl_external_textures);
	Cvar_RegisterVariable (&r_allow_replacement_md5models);
	Cvar_RegisterVariable (&r_allow_replacement_md3models);
	Cvar_RegisterVariable (&r_enhancedmodels);
	Cvar_SetCallback (&r_enhancedmodels, Mod_EnhancedModels_f);

	// johnfitz -- create notexture miptex
	r_notexture_mip = (texture_t *)Mem_Alloc (sizeof (texture_t));
	strcpy (r_notexture_mip->name, "notexture");
	r_notexture_mip->height = r_notexture_mip->width = 32;

	r_notexture_mip2 = (texture_t *)Mem_Alloc (sizeof (texture_t));
	strcpy (r_notexture_mip2->name, "notexture2");
	r_notexture_mip2->height = r_notexture_mip2->width = 32;
	// johnfitz
}

const char *MODEL_TYPE_STR (poseverttype_t kind)
{
	switch (kind)
	{
	case PV_QUAKE1:
		return "MDL";
		break;
	case PV_MD5:
	case PV_MD5_8:
		return "MD5";
		break;
	case PV_QUAKE3:
		return "MD3";
		break;
	default:
		return "(invalid)";
	}
}
/*
===============
Mod_Extradata_CheckSkin

Caches the data if needed
===============
*/
void *Mod_Extradata_CheckSkin (qmodel_t *mod, int skinnum)
{
	Mod_LoadModel (mod, true);

	if (mod->type != mod_alias)
		return mod->extradata[PV_QUAKE1];

	poseverttype_t valid_models_with_prio[PV_SIZE] = {0};
	int			   id_models_with_prio_size = 0;

	// 1. fill valid_models_with_prio in the order (MD3, MD5, MDL) selecting non-null extradata
	// there are probably smarter things to do but let's not over-engeneer this and trust the compiler instead
	for (size_t i = 0; i < PV_SIZE; i++)
	{
		if (mod->extradata[i] && (i == PV_QUAKE3))
		{
			valid_models_with_prio[id_models_with_prio_size++] = PV_QUAKE3;
			break;
		}
	}
	for (size_t i = 0; i < PV_SIZE; i++)
	{
		if (mod->extradata[i] && (i == PV_MD5))
		{
			valid_models_with_prio[id_models_with_prio_size++] = PV_MD5;
			break;
		}
	}
	for (size_t i = 0; i < PV_SIZE; i++)
	{
		if (mod->extradata[i] && (i == PV_QUAKE1))
		{
			valid_models_with_prio[id_models_with_prio_size++] = PV_QUAKE1;
			break;
		}
	}

	// by construction of Mod_LoadModel we only have 2 models at most
	assert (id_models_with_prio_size <= 2);

	byte *mdx_extradata = mod->extradata[valid_models_with_prio[0]];

	// 2. Only one model, return it whatever its kind.
	if (id_models_with_prio_size == 1)
		return mdx_extradata;

	// 3. Apply the dynamic rule MDL vs. MDX now:
	if (r_enhancedmodels.value && skinnum < ((aliashdr_t *)mdx_extradata)->numskins)
		return mdx_extradata;
	//
	return mod->extradata[PV_QUAKE1];
}

/*
===============
Mod_Extradata

Caches the data if needed
===============
*/
void *Mod_Extradata (qmodel_t *mod)
{
	return Mod_Extradata_CheckSkin (mod, 0);
}

/*
===============
Mod_PointInLeaf
===============
*/
mleaf_t *Mod_PointInLeaf (float *p, qmodel_t *model)
{
	mnode_t	 *node;
	float	  d;
	mplane_t *plane;

	if (!model || !model->nodes)
		Sys_Error ("Mod_PointInLeaf: bad model");

	node = model->nodes;
	while (1)
	{
		if (node->contents < 0)
			return (mleaf_t *)node;
		plane = node->plane;
		d = DotProduct (p, plane->normal) - plane->dist;
		if (d > 0)
			node = node->children[0];
		else
			node = node->children[1];
	}

	return NULL; // never reached
}

/*
===================
Mod_DecompressVis
===================
*/
byte *Mod_DecompressVis (const byte *in, int numvisleafs)
{
	const int row = (numvisleafs + 7) / 8;
	// A BSP row has one bit per world visleaf. Callers also access the last 32-bit word.
	const int bufsize = row + 3;
	if (bufsize > mod_decompressed_capacity)
	{
		mod_decompressed_capacity = bufsize;
		mod_decompressed = (byte *)Mem_Realloc (mod_decompressed, mod_decompressed_capacity);
		if (!mod_decompressed)
			Sys_Error ("Mod_DecompressVis: realloc() failed on %d bytes", mod_decompressed_capacity);
	}
	byte *out = mod_decompressed;
	byte *outend = out + row;
	memset (outend, 0, bufsize - row);

	if (!in)
	{ // no vis info, so make all visible
		memset (out, 0xff, row);
		return mod_decompressed;
	}

	while (out < outend)
	{
		if (*in)
		{
			*out++ = *in++;
			continue;
		}

		const size_t c = q_min (in[1], outend - out);
		in += 2;
		memset (out, 0, c);
		out += c;
	}

	return mod_decompressed;
}

/*
===================
Mod_LeafPVS
===================
*/
byte *Mod_LeafPVS (mleaf_t *leaf, qmodel_t *model)
{
	if (leaf == model->leafs)
		return Mod_NoVisPVS (model);
	return Mod_DecompressVis (leaf->compressed_vis, model->numleafs);
}

/*
===================
Mod_NoVisPVS
===================
*/
byte *Mod_NoVisPVS (qmodel_t *model)
{
	int pvsbytes;

	pvsbytes = (model->numleafs + 31) / 8;
	if (mod_novis == NULL || pvsbytes > mod_novis_capacity)
	{
		mod_novis_capacity = pvsbytes;
		mod_novis = (byte *)Mem_Realloc (mod_novis, mod_novis_capacity);
		if (!mod_novis)
			Sys_Error ("Mod_NoVisPVS: realloc() failed on %d bytes", mod_novis_capacity);
	}
	memset (mod_novis, 0xff, mod_novis_capacity);
	return mod_novis;
}

/*
===================
Mod_FreeSpriteMemory
===================
*/
static void Mod_FreeSpriteMemory (msprite_t *psprite)
{
	for (int i = 0; i < psprite->numframes; ++i)
	{
		if (psprite->frames[i].type == SPR_SINGLE)
		{
			SAFE_FREE (psprite->frames[i].frameptr);
		}
		else
		{
			mspritegroup_t *group = (mspritegroup_t *)psprite->frames[i].frameptr;
			for (int j = 0; j < group->numframes; ++j)
			{
				SAFE_FREE (group->frames[i]);
			}
			SAFE_FREE (psprite->frames[i].frameptr);
		}
	}
	psprite->numframes = 0;
}

void Mod_FreeModelLists (qmodel_t *mod)
{
	PScript_ClearSurfaceParticles (mod);
	SAFE_FREE (mod->usedtextures);
	SAFE_FREE (mod->textures);
}

static void Mod_FreeModelMemory (qmodel_t *mod)
{
	if (mod->name[0] != '*')
	{
		if ((mod->type == mod_sprite) && (mod->extradata[PV_QUAKE1]))
			Mod_FreeSpriteMemory ((msprite_t *)mod->extradata[PV_QUAKE1]);
		// Last two ones are dummy textures
		for (int i = 0; i < mod->numtextures - 2; ++i)
			SAFE_FREE (mod->textures[i]);
		for (int i = 0; i < mod->numsurfaces; ++i)
			SAFE_FREE (mod->surfaces[i].polys);
		SAFE_FREE (mod->hulls[0].clipnodes);
		SAFE_FREE (mod->submodels);
		mod->numsubmodels = 0;
		SAFE_FREE (mod->planes);
		mod->numplanes = 0;
		SAFE_FREE (mod->leafs);
		mod->numleafs = 0;
		SAFE_FREE (mod->vertexes);
		mod->numvertexes = 0;
		SAFE_FREE (mod->edges);
		mod->numedges = 0;
		SAFE_FREE (mod->nodes);
		mod->numnodes = 0;
		SAFE_FREE (mod->texinfo);
		mod->numtexinfo = 0;
		SAFE_FREE (mod->surfaces);
		mod->numsurfaces = 0;
		SAFE_FREE (mod->surfedges);
		mod->numsurfedges = 0;
		SAFE_FREE (mod->clipnodes);
		mod->numclipnodes = 0;
		SAFE_FREE (mod->marksurfaces);
		mod->nummarksurfaces = 0;
		SAFE_FREE (mod->soa_surfbounds);
		SAFE_FREE (mod->surfvis);
		SAFE_FREE (mod->soa_surfplanes);
		mod->numtextures = 0;
		SAFE_FREE (mod->visdata);
		SAFE_FREE (mod->lightdata);
		SAFE_FREE (mod->entities);
		for (int i = 0; i < PV_SIZE; ++i)
			SAFE_FREE (mod->extradata[i]);
		SAFE_FREE (mod->water_surfs);
		mod->used_water_surfs = 0;
		mod->water_surfs_specials = 0;
	}
	Mod_FreeModelLists (mod);

	if (!isDedicated)
		TexMgr_FreeTexturesForOwner (mod);
}

static qboolean Mod_CanKeepBrushModels (void)
{
	qmodel_t *world = cl.model_precache[1];
	if (!world || world->type != mod_brush || !world->is_worldmodel || world->needload || strcmp (world->name, sv.modelname) || !world->surfvis)
		return false;

	for (int i = 0; i < mod_numknown; ++i)
	{
		qmodel_t *mod = &mod_known[i];
		if (mod->needload || mod->type != mod_brush || mod->name[0] == '*')
			continue;
		// Only the world may own inline models in the shared *N namespace.
		if ((mod != world && mod->numsubmodels > 1) || !COM_FileIsPacked (mod->name, NULL))
			return false;
	}
	return Mod_CanReuseBrushModels ();
}

void Mod_ClearAll (qboolean reuse_assets)
{
	int		  i;
	qmodel_t *mod;
	const qboolean keep_brush = reuse_assets && Mod_CanKeepBrushModels ();
	Sky_ClearAll (keep_brush);
	if (!keep_brush)
	{
		Mod_ClearBrushDependencies ();
		GL_DeleteBModelAccelerationStructures ();
	}

	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (mod->type == mod_alias || (keep_brush && mod->type == mod_brush))
			continue;
		// Sprite frames and their textures come entirely from the model file.
		if (reuse_assets && mod->type == mod_sprite && !mod->needload && mod->packed && COM_FileIsPacked (mod->name, NULL))
			continue;
		mod->needload = true;
		Mod_FreeModelMemory (mod);
	}

	InvalidateTraceLineCache ();
}

/*
===================
Mod_ResetAll
===================
*/
void Mod_ResetAll (void)
{
	int		  i;
	qmodel_t *mod;

	// The index borrows its keys from mod_known.
	HashMap_Clear (mod_by_name);
	Mod_ClearBrushDependencies ();
	GLMesh_DeleteAllMeshBuffers ();
	GL_DeleteBModelAccelerationStructures ();

	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		if (!mod->needload) // otherwise Mod_ClearAll() did it already
			Mod_FreeModelMemory (mod);

		memset (mod, 0, sizeof (qmodel_t));
	}
	mod_numknown = 0;

	InvalidateTraceLineCache ();
}

/*
==================
Mod_FindName

==================
*/
qmodel_t *Mod_FindName (const char *name)
{
	if (!name[0])
		Sys_Error ("Mod_FindName: NULL name");

	qmodel_t **found = HashMap_Lookup (qmodel_t *, mod_by_name, &name);
	if (found)
		return *found;
	if (mod_numknown == MAX_MODELS)
		Sys_Error ("mod_numknown == MAX_MODELS");

	qmodel_t *mod = &mod_known[mod_numknown++];
	q_strlcpy (mod->name, name, sizeof (mod->name));
	mod->needload = true;
	const char *key = mod->name;
	HashMap_Insert (mod_by_name, &key, &mod);
	InvalidateTraceLineCache ();
	return mod;
}

/*
==================
Mod_TouchModel

==================
*/
void Mod_TouchModel (const char *name)
{
	Mod_FindName (name);
}

/*
==================
Mod_LoadModel

Loads a model into the cache
==================
*/
static qmodel_t *Mod_LoadModel (qmodel_t *mod, qboolean crash)
{
	int mod_type;
	const char *error = NULL;

	if (!mod->needload)
		return mod;

	InvalidateTraceLineCache ();

	if (mod->type == mod_alias)
	{
		for (int i = 0; i < PV_SIZE; ++i)
		{
			GLMesh_DeleteMeshBuffers ((aliashdr_t *)mod->extradata[i]);
		}
	}

	// load the model file, together with replacement overrides for .mdl, if they are available.
	// 0 is an invalid path_id, starts at 1 for existing files:
	unsigned int md5_enhanced_path_id = 0;
	unsigned int md3_enhanced_path_id = 0;

	byte *buf = NULL;

	char md3_name[MAX_QPATH], md5_name[MAX_QPATH];

	// 1. Load the original model buffer:
	buf = COM_LoadFile (mod->name, &mod->path_id);
	mod->packed = file_from_pak;

	if (!buf)
	{
		if (crash)
			Host_Error ("Mod_LoadModel: %s not found", mod->name); // johnfitz -- was "Mod_NumForName"
		return NULL;
	}

	const bool mod_is_mdl = (strcmp (COM_FileGetExtension (mod->name), "mdl") == 0);
	const bool load_enhanced_model = mod_is_mdl && r_enhancedmodels.value;

	// 2. Find MDL "enhanced" complementary models, if any:
	if (load_enhanced_model && r_allow_replacement_md3models.value)
	{
		// newname is the .mdl model with extension changed to .md3:
		COM_StripExtension (mod->name, md3_name, sizeof (md3_name));
		COM_AddExtension (md3_name, ".md3", sizeof (md3_name));

		// Search for the file but do not load it:
		//   look for it in the filesystem or pack files
		if (!COM_FileExists (md3_name, &md3_enhanced_path_id))
			md3_enhanced_path_id = 0; // file not found

		// this is a replacement only if its priority is >= MDL one, else discard it
		if (md3_enhanced_path_id < mod->path_id)
		{
			md3_enhanced_path_id = 0;
		}
	}

	if (load_enhanced_model && r_allow_replacement_md5models.value)
	{
		// newname is the .mdl model with extension changed to .md5mesh:
		COM_StripExtension (mod->name, md5_name, sizeof (md5_name));
		COM_AddExtension (md5_name, ".md5mesh", sizeof (md5_name));

		// Search for the file but do not load it:
		//   look for it in the filesystem or pack files
		if (!COM_FileExists (md5_name, &md5_enhanced_path_id))
			md5_enhanced_path_id = 0; // file not found

		// this is a replacement only if its priority is >= MDL one, else discard it
		if (md5_enhanced_path_id < mod->path_id)
		{
			md5_enhanced_path_id = 0;
		}
	}

	// 3. If there are multiple replacement models (MD3 + MD5) only keep the one with the highest prio
	//  in case of equality, MD3 wins.
	if (md3_enhanced_path_id && md5_enhanced_path_id)
	{
		if (md5_enhanced_path_id > md3_enhanced_path_id)
			md3_enhanced_path_id = 0;
		else
			md5_enhanced_path_id = 0;
	}

	// 4. Load the (unique) selected complementary model :
	if (md3_enhanced_path_id)
	{
		byte		*md3_buf = COM_LoadFile (md3_name, &md3_enhanced_path_id);
		// To assure that the external resources associated with MD3
		// are properly filtered/loaded, we need to set mod->path_id = md3_enhanced_path_id temporarilly
		unsigned int original_path_id = mod->path_id;
		mod->path_id = md3_enhanced_path_id;
		Mod_LoadMD3Model (mod, md3_buf);
		mod->path_id = original_path_id;
		Mem_Free (md3_buf);
	}
	else if (md5_enhanced_path_id)
	{
		byte		*md5_buf = COM_LoadFile (md5_name, &md5_enhanced_path_id);
		// To assure that the external resources associated with MD5
		// are properly filtered/loaded, we need to set mod->path_id = md5_enhanced_path_id temporarilly
		unsigned int original_path_id = mod->path_id;
		mod->path_id = md5_enhanced_path_id;
		Mod_LoadMD5MeshModel (mod, md5_buf);
		mod->path_id = original_path_id;
		Mem_Free (md5_buf);
	}

	// 5. Finally, Load the original model, calling the appropriate loader:
	mod->needload = false;

	mod_type = (buf[0] | (buf[1] << 8) | (buf[2] << 16) | (buf[3] << 24));
	switch (mod_type)
	{
	case IDPOLYHEADER:
		Mod_LoadAliasModel (mod, buf);
		break;

	case IDSPRITEHEADER:
		Mod_LoadSpriteModel (mod, buf);
		break;

	//
	case IDMD5HEADER:
	{
		// by construction this is a "native" MD5 model, NOT a .mdl replacement so md5_enhanced_path_id = 0 here
		assert (md5_enhanced_path_id == 0);
		if (!Mod_LoadMD5MeshModel (mod, (const void *)buf))
			Sys_Error ("Mod_LoadModel: failed to load %s", mod->name);
	}
	break;

	//
	case IDMD3HEADER:
	{
		// by construction this is a "native" MD3 model, NOT a .mdl replacement so md3_enhanced_path_id = 0 here
		assert (md3_enhanced_path_id == 0);
		Mod_LoadMD3Model (mod, (const void *)buf);
	}
	break;

	default:
	{
		char loadname[MAX_QPATH];
		COM_FileBase (mod->name, loadname, sizeof (loadname));
		error = Mod_LoadBrushModel (mod, loadname, buf);
	}
	break;
	}

	Mem_Free (buf);
	if (error)
		Host_Error ("%s: %s", mod->name, error);
	return mod;
}

/*
==================
Mod_ForName

Loads in a model for the given name
==================
*/
qmodel_t *Mod_ForName (const char *name, qboolean crash)
{
	qmodel_t *mod;

	mod = Mod_FindName (name);

	return Mod_LoadModel (mod, crash);
}

static qboolean nameInList (const char *list, const char *name)
{
	const char *s;
	char		tmp[MAX_QPATH];
	int			i;

	s = list;

	while (*s)
	{
		// make a copy until the next comma or end of string
		i = 0;
		while (*s && *s != ',')
		{
			if (i < MAX_QPATH - 1)
				tmp[i++] = *s;
			s++;
		}
		tmp[i] = '\0';
		// compare it to the model name
		if (!strcmp (name, tmp))
		{
			return true;
		}
		// search forwards to the next comma or end of string
		while (*s && *s == ',')
			s++;
	}
	return false;
}

/*
=================
Mod_SetExtraFlags -- johnfitz -- set up extra flags that aren't in the mdl
=================
*/
void Mod_SetExtraFlags (qmodel_t *mod)
{
	extern cvar_t r_nolerp_list;

	if (!mod)
		return;

	mod->flags &= (0xFF | MF_HOLEY); // only preserve first byte, plus MF_HOLEY

	if (mod->type == mod_alias)
	{
		// nolerp flag
		if (nameInList (r_nolerp_list.string, mod->name))
			mod->flags |= MOD_NOLERP;

		// fullbright hack (TODO: make this a cvar list)
		if (!strcmp (mod->name, "progs/flame2.mdl") || !strcmp (mod->name, "progs/flame.mdl") || !strcmp (mod->name, "progs/boss.mdl"))
			mod->flags |= MOD_FBRIGHTHACK;
	}

	PScript_UpdateModelEffects (mod);
}

/*
================
Mod_Print
================
*/
void Mod_Print (void)
{
	int		  i;
	qmodel_t *mod;

	Con_SafePrintf ("Cached models:\n"); // johnfitz -- safeprint instead of print
	for (i = 0, mod = mod_known; i < mod_numknown; i++, mod++)
	{
		Con_SafePrintf (
			"MDL:%s || MD5:%s || MD3:%s  -  %s\n", (mod->extradata[PV_QUAKE1]) ? "YES" : " no", (mod->extradata[PV_MD5]) ? "YES" : " no",
			(mod->extradata[PV_QUAKE3]) ? "YES" : " no", mod->name); // johnfitz -- safeprint instead of print
	}
	Con_Printf ("%i models\n", mod_numknown); // johnfitz -- print the total too
}
