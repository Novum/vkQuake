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

#include "quakedef.h"
#include "skin.h"

/*
=================
Mod_CheckFullbrights -- johnfitz
=================
*/
qboolean Mod_CheckFullbrights (byte *pixels, int count)
{
	int i;
	for (i = 0; i < count; i++)
		if (*pixels++ > 223)
			return true;
	return false;
}

gltexture_t *Mod_LoadFullbrightTexture (qmodel_t *mod, aliashdr_t *surf, const char *texname)
{
	// make a safe copy of texname to manage va() trensient usage
	char texname_copy[MAX_QPATH];
	q_strlcpy (texname_copy, texname, MAX_QPATH);

	// try to find matching glow texture :
	unsigned int fb_width = 0;
	unsigned int fb_height = 0;

	// unsupported format by default
	enum srcformat fb_fmt = SRC_INDEXED;

	void *fb_data = Image_LoadImage (texname_copy, (int *)&fb_width, (int *)&fb_height, &fb_fmt, mod->path_id, NULL);

	// fb texture found:
	if (fb_data)
	{
		if (fb_fmt != SRC_RGBA)
		{
			Con_Warning ("%s fbrights not RGBA, skipped.\n", texname_copy);
			Mem_Free (fb_data);
			return NULL;
		}

		// Normalize pixels for additive blending as in INDEXED: fullbright pixels have alpha > 0 => force alpha = 255 anyway.
		// otherwhise for transparent pixels (alpha = 0) => force alapha = 255 AND force color = black.
		for (size_t pixel_index = 0; pixel_index < (size_t)fb_width * (size_t)fb_height; pixel_index++)
		{
			uint32_t *rgba_pixel = (uint32_t *)fb_data + pixel_index;
			byte	 *rgba_component = (byte *)rgba_pixel;

			// not transparent pixels are the fulbright ones, otherwise they are the mask.
			if (rgba_component[3] == 0)
			{
				// transparent pixels / mask are forced to black.
				rgba_component[0] = 0;
				rgba_component[1] = 0;
				rgba_component[2] = 0;
			}

			// always force alpha = 255 for all pixels
			rgba_component[3] = 255;
		}

		gltexture_t *loaded_texture =
			TexMgr_LoadImage (mod, texname_copy, fb_width, fb_height, SRC_RGBA, (byte *)fb_data, texname_copy, 0, TEXPREF_ALPHA | TEXPREF_MIPMAP);
		Mem_Free (fb_data);

		return loaded_texture;
	}

	return NULL;
}

/*
===============
Mod_LoadMDXSkinTask
===============
*/
typedef struct load_skin_MDX_task_args_s
{
	qmodel_t   *mod;
	aliashdr_t *surf;
	skin_def_t *skins; // skins * framegroups table
} load_skin_MDX_task_args_t;

static void Mod_LoadMDXSkinTask (int i, load_skin_MDX_task_args_t *args)
{
	qmodel_t   *mod = args->mod;
	aliashdr_t *surf = args->surf;
	skin_def_t *skins = args->skins;

	assert (surf->poseverttype != PV_QUAKE1);

	const int skin_index = i / MAX_FRAMEGROUPS;
	const int f = i - skin_index * MAX_FRAMEGROUPS;

	const char *basic_texname = skins[skin_index].framegroups[f].c_str;

	if (!basic_texname)
		return;

#define TRY_LOAD_FULLBRIGHTS(tex_name)                                                         \
	do                                                                                         \
	{                                                                                          \
		if (!surf->fbtextures[skin_index][f])                                                  \
		{                                                                                      \
			surf->fbtextures[skin_index][f] = Mod_LoadFullbrightTexture (mod, surf, tex_name); \
		}                                                                                      \
	} while (0);

	unsigned int fwidth, fheight;

	void *data;
	char  texname[MAX_QPATH] = {0};
	q_snprintf (texname, sizeof (texname), "%s", basic_texname);

	enum srcformat fmt = SRC_RGBA;

	data = Image_LoadImage (texname, (int *)&fwidth, (int *)&fheight, &fmt, mod->path_id, NULL);

	if (!data)
	{
		q_snprintf (texname, sizeof (texname), "progs/%s", basic_texname);
		data = Image_LoadImage (texname, (int *)&fwidth, (int *)&fheight, &fmt, mod->path_id, NULL);
	}
	if (!data)
	{
		q_snprintf (texname, sizeof (texname), "textures/%s", basic_texname);
		data = Image_LoadImage (texname, (int *)&fwidth, (int *)&fheight, &fmt, mod->path_id, NULL);
	}

	if (data) // load external image
	{
		surf->gltextures[skin_index][f] =
			TexMgr_LoadImage (mod, texname, fwidth, fheight, fmt, data, texname, 0, TEXPREF_ALPHA | TEXPREF_NOBRIGHT | TEXPREF_MIPMAP);

		// no fullbrights by default.
		assert (surf->fbtextures[skin_index][f] == NULL);

		// initialize skinsizes:
		if (i == 0)
		{
			surf->skinwidth = surf->gltextures[0][0] ? surf->gltextures[0][0]->width : 1;
			surf->skinheight = surf->gltextures[0][0] ? surf->gltextures[0][0]->height : 1;
		}

		if (fmt == SRC_INDEXED)
		{
			if (f == 0)
			{
				size_t size = fwidth * fheight;
				byte  *texels = (byte *)Mem_Alloc (size);
				surf->texels[surf->numskins] = texels;
				memcpy (texels, data, size);
			}
			// 8bit base texture. use it for fullbrights.
			for (size_t j = 0; j < fwidth * fheight; j++)
			{
				if (((byte *)data)[j] > 223)
				{
					surf->fbtextures[skin_index][f] = TexMgr_LoadImage (
						mod, va ("%s_luma", basic_texname), fwidth, fheight, SRC_INDEXED, data, texname, 0,
						TEXPREF_ALPHA | TEXPREF_MIPMAP | TEXPREF_FULLBRIGHT);
					break;
				}
			}
		}
		else
		{
			// we found a 32bit base texture, try to fetch the fullbrights counterparts
			// Same as skins, try first the same location as the model, then 'progs/', then 'textures/' if not found.
			assert (surf->fbtextures[skin_index][f] == NULL);

			TRY_LOAD_FULLBRIGHTS (va ("%s_glow", basic_texname));
			TRY_LOAD_FULLBRIGHTS (va ("%s_luma", basic_texname));
			TRY_LOAD_FULLBRIGHTS (va ("progs/%s_glow", basic_texname));
			TRY_LOAD_FULLBRIGHTS (va ("progs/%s_luma", basic_texname));
			TRY_LOAD_FULLBRIGHTS (va ("textures/%s_glow", basic_texname));
			TRY_LOAD_FULLBRIGHTS (va ("textures/%s_luma", basic_texname));
		}

		Mem_Free (data);
	}

#undef TRY_LOAD_FULLBRIGHTS
}
/*
=====================
Mod_LoadMDXSkinsByIndex : generic method to load skins for MD3/MD5 exploring standard search paths,
parametrized by skin and framegroup index and skin_texture_pattern_fn.
returns the number of successfully loaded (i.e. up to numskins) skins for surf.
=====================
*/
size_t Mod_LoadMDXSkinsByIndex (
	qmodel_t *mod, aliashdr_t *surf, all_surfaces_def_t *surf_defs, int surf_index, size_t numsurfaces, size_t numskins, const char *basename,
	skin_base_name_fn skin_pattern_func)
{
	// for each skin:
	size_t nb_loaded_skins = 0;

	TEMP_ALLOC_ZEROED (skin_def_t, skin_table, numskins);

	int effective_num_skins = 0;

	// Populate basic texture names:
	for (int skin_index = 0; skin_index < numskins; skin_index++)
	{
		for (int f = 0; f < countof (surf->gltextures[0]); f++)
		{
			// Generate basic skin name:
			skin_pattern_func (mod, surf, surf_defs, surf_index, numsurfaces, skin_index, f, basename, skin_table[skin_index].framegroups[f].c_str);

			if (strlen (skin_table[skin_index].framegroups[f].c_str) == 0)
			{
				// No more framegroup
				break;
			}
			skin_table[skin_index].numframegroups++;
		}
		if (skin_table[skin_index].numframegroups)
		{
			effective_num_skins++;
		}
		else
			break;
	}

	// load textures: (concurrently)
	load_skin_MDX_task_args_t args = {.mod = mod, .surf = surf, .skins = skin_table};

	if (!Tasks_IsWorker () && effective_num_skins > 1)
	{
		task_handle_t task =
			Task_AllocateAssignIndexedFuncAndSubmit ((task_indexed_func_t)Mod_LoadMDXSkinTask, effective_num_skins * MAX_FRAMEGROUPS, &args, sizeof (args));
		Task_Join (task, TASK_TIMEOUT_INFINITE);
	}
	else
	{
		for (int i = 0; i < effective_num_skins * MAX_FRAMEGROUPS; i++)
		{
			Mod_LoadMDXSkinTask (i, &args);
		}
	}

	// normalize skin definitions:
	// fills out animation array based on existing data (from Ironwail Mod_LoadMD3_PopulateAnimation)
	for (int skin_index = 0; skin_index < effective_num_skins; skin_index++)
	{
		int frame_count = 0;
		for (int framegroup_index = 0; framegroup_index < skin_table[skin_index].numframegroups; framegroup_index++)
		{
			if (surf->gltextures[skin_index][framegroup_index])
				frame_count++;
		}

		if (frame_count)
			nb_loaded_skins++;

		switch (frame_count)
		{
		case 1:
			surf->gltextures[skin_index][1] = surf->gltextures[skin_index][0];
			surf->fbtextures[skin_index][1] = surf->fbtextures[skin_index][0];
			surf->gltextures[skin_index][2] = surf->gltextures[skin_index][0];
			surf->fbtextures[skin_index][2] = surf->fbtextures[skin_index][0];
			surf->gltextures[skin_index][3] = surf->gltextures[skin_index][0];
			surf->fbtextures[skin_index][3] = surf->fbtextures[skin_index][0];
			break;
		case 2:
			surf->gltextures[skin_index][2] = surf->gltextures[skin_index][0];
			surf->fbtextures[skin_index][2] = surf->fbtextures[skin_index][0];
			surf->gltextures[skin_index][3] = surf->gltextures[skin_index][1];
			surf->fbtextures[skin_index][3] = surf->fbtextures[skin_index][1];
			break;
		case 3:
			surf->gltextures[skin_index][3] = surf->gltextures[skin_index][0];
			surf->fbtextures[skin_index][3] = surf->fbtextures[skin_index][0];
			break;
		default: // either full or impossible situation, either way nothing to do really
			break;
		}
	}

	TEMP_FREE (skin_table);

	return nb_loaded_skins;
}

void Mod_MD5SkinName (
	qmodel_t *mod, aliashdr_t *surf, all_surfaces_def_t *surf_defs, int surf_index, size_t numsurfaces, int skin_index, int framegroup_index,
	const char *basename, char output_name[MAX_QPATH])
{
	q_snprintf (output_name, MAX_QPATH, "%s_%02u_%02u", basename, skin_index, framegroup_index);
}
