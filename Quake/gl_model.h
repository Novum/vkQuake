/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2010-2014 QuakeSpasm developers
Copyright (C) 2016 Axel Gneiting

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

#ifndef __MODEL__
#define __MODEL__

#include "modelgen.h"
#include "spritegn.h"
#include "atomics.h"
#include "static_models.h"

/*

d*_t structures are on-disk representations
m*_t structures are in-memory

*/

/*
==============================================================================

BRUSH MODELS

==============================================================================
*/

//
// in memory representation
//
// !!! if this is changed, it must be changed in asm_draw.h too !!!
typedef struct
{
	vec3_t position;
} mvertex_t;

#define SIDE_FRONT 0
#define SIDE_BACK  1
#define SIDE_ON	   2

// plane_t structure
typedef struct mplane_s
{
	vec3_t normal;
	float  dist;
	byte   type;	 // for texture axis selection and fast side tests
	byte   signbits; // signx + signy<<1 + signz<<1
	byte   pad[2];
} mplane_t;

// ericw -- each texture has two chains, so we can clear the model chains
//          without affecting the world
typedef enum
{
	chain_world,
	chain_model_0,
	chain_model_1,
	chain_model_2,
	chain_model_3,
	chain_model_4,
	chain_model_5,
	chain_alpha_model_across_water,
	chain_alpha_model,
	chain_num,
} texchain_t;

typedef uintptr_t src_offset_t;

typedef enum
{
	TEXTYPE_DEFAULT,
	TEXTYPE_CUTOUT,
	TEXTYPE_SKY,
	TEXTYPE_LAVA,
	TEXTYPE_SLIME,
	TEXTYPE_TELE,
	TEXTYPE_WATER,

	TEXTYPE_COUNT,

	TEXTYPE_FIRSTLIQUID = TEXTYPE_LAVA,
	TEXTYPE_LASTLIQUID = TEXTYPE_WATER,
	TEXTYPE_NUMLIQUIDS = TEXTYPE_LASTLIQUID + 1 - TEXTYPE_FIRSTLIQUID,
} textype_t;

#define TEXTYPE_ISLIQUID(x) ((unsigned)((x) - TEXTYPE_FIRSTLIQUID) < (unsigned)TEXTYPE_NUMLIQUIDS)

typedef struct texture_s
{
	char				name[16];
	char				material[256]; // the name its files are looked for under: name, unless the map's Q_TEXTURE_NAMES lump gives a longer one
	unsigned			width, height;
	unsigned			shift; // Q64
	textype_t			type;
	char				source_file[MAX_QPATH];	  // relative filepath to data source, or "" if source is in memory
	src_offset_t		source_offset;			  // offset from start of BSP file for BSP textures
	struct gltexture_s *gltexture;				  // johnfitz -- pointer to gltexture
	struct gltexture_s *fullbright;				  // johnfitz -- fullbright mask texture
	struct gltexture_s *warpimage;				  // johnfitz -- for water animation
	atomic_uint32_t		update_warp;			  // johnfitz -- update warp this frame
	struct msurface_s  *texturechains[chain_num]; // for texture chains
	uint32_t			chain_size[chain_num];	  // for texture chains
	int					anim_total;				  // total tenths in sequence ( 0 = no)
	int					anim_min, anim_max;		  // time for this frame min <=time< max
	struct texture_s   *anim_next;				  // in the animation sequence
	struct texture_s   *alternate_anims;		  // bmodels in frmae 1 use these
	unsigned			offsets[MIPLEVELS];		  // four mip maps stored
	qboolean			palette;
	float				emission_scale; // how much of its material's light it gives, from the map's Q_TEXTURE_EMISSION lump; 0 or 1 for all of it
	byte			   *material_pixels; // the picture made of a material file's colour and opacity pictures: its gltexture's source, freed with it
	int					material_width, material_height; // material_pixels' size
	struct cutout_mask_s *cutout_mask;	 // what a cutout's alpha test keeps, for collision (world_cutout.c): made when first wanted
	qboolean			  cutout_mask_tried;
} texture_t;

/* The multiple of its material's light a texture gives: 1 for one the map gives none, or that was never loaded from a map. */
static inline float Mod_TextureEmissionScale (const texture_t *texture)
{
	return texture && texture->emission_scale > 0 && texture->emission_scale <= 65536.0f ? texture->emission_scale : 1.0f;
}

#define SURF_PLANEBACK		2
#define SURF_DRAWSKY		4
#define SURF_DRAWSPRITE		8
#define SURF_DRAWTURB		0x10
#define SURF_DRAWTILED		0x20
#define SURF_DRAWBACKGROUND 0x40
#define SURF_UNDERWATER		0x80
#define SURF_NOTEXTURE		0x100 // johnfitz
#define SURF_DRAWFENCE		0x200
#define SURF_DRAWLAVA		0x400
#define SURF_DRAWSLIME		0x800
#define SURF_DRAWTELE		0x1000
#define SURF_DRAWWATER		0x2000

// !!! if this is changed, it must be changed in asm_draw.h too !!!
typedef struct
{
	unsigned int v[2];
	unsigned int cachededgeoffset;
} medge_t;

typedef struct
{
	float	   vecs[2][4];
	texture_t *texture;
	int		   flags;
	int		   tex_idx;
} mtexinfo_t;

#define VERTEXSIZE 10

typedef struct glpoly_s
{
	struct glpoly_s *next;
	int				 numverts;
	float			 verts[4][VERTEXSIZE]; // variable sized (xyz s1t1 s2t2 normal)
} glpoly_t;

typedef struct msurface_s
{
	int visframe; // should be drawn when node is crossed

	mplane_t *plane;
	int		  flags;

	int firstedge; // look up in model->surfedges[], negative numbers
	int numedges;  // are backwards edges

	short texturemins[2];
	short extents[2];

	int light_s, light_t; // gl lightmap coordinates

	glpoly_t		  *polys; // multiple if warped
	struct msurface_s *texturechains[chain_num];

	mtexinfo_t *texinfo;
	int			indirect_idx;

	int vbo_firstvert; // index of this surface's first vert in the VBO

	// lighting info
	int			 dlightframe;
	unsigned int dlightbits[(MAX_DLIGHTS + 31) >> 5];
	// int is 32 bits, need an array for MAX_DLIGHTS > 32

	int		 lightmaptexturenum;
	byte	 styles[MAXLIGHTMAPS];
	uint32_t styles_bitmap;				 // bitmap of styles used (16..64 OR-folded into bits 16..31)
	int		 cached_light[MAXLIGHTMAPS]; // values currently used in lightmap
	qboolean cached_dlight;				 // true if dynamic light in cache
	byte	*samples;					 // [numstyles*surfsize]
} msurface_t;

typedef struct mnode_s
{
	// common with leaf
	int	  contents;	  // 0, to differentiate from leafs
	float minmaxs[6]; // for bounding box culling

	// node specific
	unsigned int	firstsurface;
	unsigned int	numsurfaces;
	mplane_t	   *plane;
	struct mnode_s *children[2];
} mnode_t;

typedef struct mleaf_s
{
	// common with node
	int	  contents;	  // wil be a negative contents number
	float minmaxs[6]; // for bounding box culling

	// leaf specific
	int		 nummarksurfaces;
	int		 combined_deps; // contains index into brush_deps_data[] with used warp and lightmap textures
	byte	 ambient_sound_level[NUM_AMBIENTS];
	byte	*compressed_vis;
	int		*firstmarksurface;
	efrag_t *efrags;
} mleaf_t;

// johnfitz -- for clipnodes>32k
typedef struct mclipnode_s
{
	int planenum;
	int children[2]; // negative numbers are contents
} mclipnode_t;
// johnfitz

// !!! if this is changed, it must be changed in asm_i386.h too !!!
typedef struct
{
	mclipnode_t *clipnodes; // johnfitz -- was dclipnode_t
	mplane_t	*planes;
	int			 firstclipnode;
	int			 lastclipnode;
	vec3_t		 clip_mins;
	vec3_t		 clip_maxs;
} hull_t;

typedef float soa_aabb_t[2 * 3 * 8]; // 8 AABB's in SoA form
typedef float soa_plane_t[4 * 8];	 // 8 planes in SoA form

/*
==============================================================================

SPRITE MODELS

==============================================================================
*/

// FIXME: shorten these?
typedef struct mspriteframe_s
{
	int					width, height;
	float				up, down, left, right;
	float				smax, tmax; // johnfitz -- image might be padded
	struct gltexture_s *gltexture;
} mspriteframe_t;

typedef struct
{
	int				numframes;
	float		   *intervals;
	mspriteframe_t *frames[1];
} mspritegroup_t;

typedef struct
{
	spriteframetype_t type;
	mspriteframe_t	 *frameptr;
} mspriteframedesc_t;

typedef struct
{
	int				   type;
	int				   maxwidth;
	int				   maxheight;
	int				   numframes;
	mspriteframedesc_t frames[1];
} msprite_t;

/*
==============================================================================

ALIAS MODELS

Alias models are position independent, so the cache manager can move them.
==============================================================================
*/

//-- from RMQEngine
// split out to keep vertex sizes down
typedef struct aliasmesh_s
{
	float		   st[2];
	unsigned short vertindex;
} aliasmesh_t;

typedef struct meshxyz_s
{
	// 16bit unsigned to fit both MDL and MD3,
	// the alias vertex shader maps this on [0,1]
	unsigned short xyz[4];
	signed char	   normal[4];
} meshxyz_t;

typedef struct meshst_s
{
	float st[2];
} meshst_t;
//--

typedef struct
{
	int		   firstpose;
	int		   numposes;
	float	   interval;
	trivertx_t bboxmin;
	trivertx_t bboxmax;
	int		   frame;
	char	   name[16];
} maliasframedesc_t;

// !!! if this is changed, it must be changed in asm_draw.h too !!!
typedef struct mtriangle_s
{
	int facesfront;
	int vertindex[3];
} mtriangle_t;

#define MAX_SKINS 32

typedef struct aliashdr_s		  aliashdr_t;
typedef struct glheapallocation_s glheapallocation_t;
struct rc_alias_mesh_s;

typedef enum
{
	PV_QUAKE1 = 0, // trivertx_t (MDL)
	PV_MD5,		   // md5vert_t (MD5, up to 4 influences)
	PV_MD5_8,	   // md5vert8_t (MD5, up to 8 influences)
	PV_QUAKE3,	   // md3XyzNormal_t (MD3)
	PV_SIZE
} poseverttype_t;

#define MAX_FRAMEGROUPS 4

typedef struct aliashdr_s
{
	int					ident;
	int					version;
	vec3_t				scale;
	vec3_t				scale_origin;
	float				boundingradius;
	vec3_t				eyeposition;
	int					numskins;
	int					skinwidth;
	int					skinheight;
	int					numverts;
	int					numtris;
	int					numframes;
	synctype_t			synctype;
	int					flags;
	float				size;
	int					numindexes;
	int					numverts_vbo;
	int					numposes;
	aliashdr_t		   *nextsurface; // spike
	int					numjoints;	 // spike -- for md5
	float				uv_density;	 // how much of a texture's side one unit of the surface covers, on average; 0 when not known
	float				uv_center[3], uv_radius; // with uv_density: a sphere around the surface as it is loaded, for how near it is drawn
	poseverttype_t		poseverttype;
	struct gltexture_s *gltextures[MAX_SKINS][MAX_FRAMEGROUPS]; // johnfitz
	struct gltexture_s *fbtextures[MAX_SKINS][MAX_FRAMEGROUPS]; // johnfitz
	byte			   *texels[MAX_SKINS];						// only for player skins
	VkBuffer			vertex_buffer;
	glheapallocation_t *vertex_allocation;
	VkDeviceAddress		vertex_buffer_address;
	VkBuffer			index_buffer;
	glheapallocation_t *index_allocation;
	VkDeviceAddress		index_buffer_address;
	int					vbostofs; // offset in vbo of hdr->numverts_vbo meshst_t
	VkBuffer			joints_buffer;
	glheapallocation_t *joints_allocation;
	VkDeviceAddress		joints_buffer_address;
	VkDescriptorSet		joints_set;
	int					num_skeleton_indexes;
	VkBuffer			skeleton_index_buffer;
	glheapallocation_t *skeleton_index_allocation;
	struct rc_alias_mesh_s *radiance_mesh; // optional retained MDL/MD3 source
	struct alias_skeleton_s *skeleton;	   // MD5, first surface only: the joints, kept for what moves them besides animation
	struct mdx_model_s		*mdx;		   // MDX, first surface only: the file as read, with its morph targets
	byte				   *mdx_vertexes;  // MDX, each surface that morphs: its vertices as uploaded, for a face moved for one entity (lip sync)
	maliasframedesc_t	frames[1]; // variable sized
} aliashdr_t;

/*
==============================================================================
SKIN DEFINITIONS
==============================================================================
*/
#define MAX_SURFACES 32

typedef struct qpath_str_s
{
	char c_str[MAX_QPATH];
} qpath_str_t;

typedef struct skin_def_s
{
	qpath_str_t framegroups[MAX_FRAMEGROUPS];
	size_t		numframegroups;
} skin_def_t;

typedef struct surface_def_s
{
	qpath_str_t surfname;
	skin_def_t	skins[MAX_SKINS];
	size_t		numskins;
} surface_def_t;

typedef struct all_surfaces_def_s
{
	surface_def_t surfaces[MAX_SURFACES];
	size_t		  numsurfaces;
} all_surfaces_def_t;

/*
==============================================================================
MD5 MODELS
==============================================================================
*/

// little-endian 4-byte "MD5V" header
#define IDMD5HEADER (('M' << 0) + ('D' << 8) + ('5' << 16) + ('V' << 24))
#define MD5_VERSION "10"

#define NUM_JOINT_INFLUENCES_4_WEIGHT 4
#define NUM_JOINT_INFLUENCES_8_WEIGHT 8

typedef struct md5vert_s
{
	float xyz[3];
	float norm[3];
	float st[2]; // these are separate for consistency
	byte  joint_weights[NUM_JOINT_INFLUENCES_4_WEIGHT];
	byte  joint_indices[NUM_JOINT_INFLUENCES_4_WEIGHT];
	float joint_position_x[NUM_JOINT_INFLUENCES_4_WEIGHT]; // weighted joint-local positions
	float joint_position_y[NUM_JOINT_INFLUENCES_4_WEIGHT];
	float joint_position_z[NUM_JOINT_INFLUENCES_4_WEIGHT];
} md5vert_t;

typedef struct md5vert8_s
{
	float xyz[3];
	float norm[3];
	float st[2]; // these are separate for consistency
	byte  joint_weights[NUM_JOINT_INFLUENCES_8_WEIGHT];
	byte  joint_indices[NUM_JOINT_INFLUENCES_8_WEIGHT];
	float joint_position_x[NUM_JOINT_INFLUENCES_8_WEIGHT]; // weighted joint-local positions
	float joint_position_y[NUM_JOINT_INFLUENCES_8_WEIGHT];
	float joint_position_z[NUM_JOINT_INFLUENCES_8_WEIGHT];
} md5vert8_t;

COMPILE_TIME_ASSERT (md5vert_t, sizeof (md5vert_t) == 88);
COMPILE_TIME_ASSERT (md5vert8_t, sizeof (md5vert8_t) == 144);

typedef struct jointpose_s
{
	float mat[12];
} jointpose_t; // pose data for a single joint.

/* An MD5 model's skeleton as the loader read it, kept on the processor's
 * side: the server makes ragdolls of it. One block of memory, freed with the
 * model's buffers. Transforms are in the model's space. */
typedef struct alias_skeleton_s
{
	int			 numjoints, numposes;
	short		*parents;	   /* a joint's parent comes before it; -1 for none */
	byte		*skinned;	   /* nonzero for a joint some of the mesh is weighted to */
	jointpose_t *bind;		   /* each joint in the pose the mesh was made in */
	jointpose_t *inverse_bind; /* and back from it */
	jointpose_t *poses;		   /* numposes times numjoints: each joint in each pose of the animation */
	char (*names)[32];		   /* what each joint is called, cut short if it was longer */
} alias_skeleton_t;

/*
==============================================================================
MD3 MODELS
==============================================================================
*/

#define MD3_VERSION 15
#define IDMD3HEADER (('I' << 0) | ('D' << 8) | ('P' << 16) | ('3' << 24))

/////////////////////////////////////////////////
// MD3 vertex+norm file format:
typedef struct md3XyzNormal_s
{
	short xyz[3];
	byte  latlong[2];
} md3XyzNormal_t;

// MD3 scale is a constant
#define MD3_XYZ_SCALE (1.0f / 64.0f)

// structures from Tenebrae
typedef struct md3Header_s
{
	int ident;
	int version;

	char name[64];

	int flags; // assumed to match quake1 models, for lack of somewhere better.

	int numFrames;
	int numTags;
	int numSurfaces;

	int numSkins;

	int ofsFrames;
	int ofsTags;
	int ofsSurfaces;
	int ofsEnd;
} md3Header_t;

// then has header->numFrames of these at header->ofs_Frames
typedef struct md3Frame_s
{
	vec3_t bounds[2];
	vec3_t localOrigin;
	float  radius;
	char   name[16];
} md3Frame_t;

// there are header->numSurfaces of these at header->ofsSurfaces, following from ofsEnd
typedef struct md3Surface_s
{
	int ident; //

	char name[64]; // polyset name

	int flags;
	int numFrames; // all surfaces in a model should have the same

	int numShaders; // all surfaces in a model should have the same
	int numVerts;

	int numTriangles;
	int ofsTriangles;

	int ofsShaders;	   // offset from start of md3Surface_t
	int ofsSt;		   // texture coords are common for all frames
	int ofsXyzNormals; // numVerts * numFrames

	int ofsEnd; // next surface follows
} md3Surface_t;

// surf->numTriangles at surf+surf->ofsTriangles
typedef struct md3Triangle_s
{
	int indexes[3];
} md3Triangle_t;

// surf->numVerts at surf+surf->ofsSt
typedef struct md3St_s
{
	float s;
	float t;
} md3St_t;

typedef struct md3Shader_s
{
	char name[64];
	int	 shaderIndex;
} md3Shader_t;

//===================================================================

// QS limits : vkQuake is no longer constrained by QS limits,
// so those values are only used to trace QS incompatibilities.
#define MAXALIASVERTS_QS 2400 // johnfitz -- was 1024
#define MAXALIASTRIS_QS	 4096 // ericw -- was 2048

// vkQuake limits:
#define MAXALIASVERTS  0x7fff // same as Ironwail. Could we go until 0xFFFF with VK_INDEX_TYPE_UINT16 in vk case ?
#define MAXALIASFRAMES 2048	  // spike -- was 256

extern stvert_t		stverts[MAXALIASVERTS];
extern mtriangle_t *triangles;
extern trivertx_t  *poseverts[MAXALIASFRAMES];

//===================================================================

//
// Whole model
//

typedef enum
{
	mod_brush,
	mod_sprite,
	mod_alias
} modtype_t;

#define EF_ROCKET  1		  // leave a trail
#define EF_GRENADE 2		  // leave a trail
#define EF_GIB	   4		  // leave a trail
#define EF_ROTATE  8		  // rotate (bonus items)
#define EF_TRACER  16		  // green split trail
#define EF_ZOMGIB  32		  // small blood trail
#define EF_TRACER2 64		  // orange split trail + rotate
#define EF_TRACER3 128		  // purple trail
#define MF_HOLEY   (1u << 14) // MarkV/QSS -- make index 255 transparent on mdl's

// johnfitz -- extra flags for rendering
#define MOD_NOLERP		 256  // don't lerp when animating
#define MOD_FBRIGHTHACK	 1024 // when fullbrights are disabled, use a hack to render this model brighter
// johnfitz
// spike -- added this for particle stuff
#define MOD_EMITREPLACE	 2048 // particle effect completely replaces the model (for flames or whatever).
#define MOD_EMITFORWARDS 4096 // particle effect is emitted forwards, rather than downwards. why down? good question.
// spike

struct glheap_s;
struct glheapnode_s;

typedef struct qmodel_s
{
	char		 name[MAX_QPATH];
	qboolean	 is_worldmodel; // only true for a map
	unsigned int path_id;		// path id of the game directory
								// that this model came from
	qboolean	 needload;		// bmodels and sprites don't cache normally
	qsm_data_t *static_models; // owned only by the compiled world model

	modtype_t  type;
	int		   numframes;
	synctype_t synctype;

	int flags;

	int					  emiteffect;  // spike -- this effect is emitted per-frame by entities with this model
	int					  traileffect; // spike -- this effect is used when entities move
	struct skytris_s	 *skytris;	   // spike -- surface-based particle emission for this model
	struct skytriblock_s *skytrimem;   // spike -- surface-based particle emission for this model (for better cache performance+less allocs)
	double				  skytime;	   // doesn't really cope with multiples. oh well...
	//
	// volume occupied by the model graphics
	//
	vec3_t				  mins, maxs;
	vec3_t				  ymins, ymaxs; // johnfitz -- bounds for entities with nonzero yaw
	vec3_t				  rmins, rmaxs; // johnfitz -- bounds for entities with nonzero pitch or roll
	// johnfitz -- removed float radius;

	//
	// solid volume for clipping
	//
	qboolean clipbox;
	vec3_t	 clipmins, clipmaxs;

	//
	// brush model
	//
	int firstmodelsurface, nummodelsurfaces;

	int		  numsubmodels;
	dmodel_t *submodels;

	int		  numplanes;
	mplane_t *planes;

	int		 numleafs; // number of visible leafs, not counting 0
	mleaf_t *leafs;

	int		   numvertexes;
	mvertex_t *vertexes;

	int		 numedges;
	medge_t *edges;

	int		 numnodes;
	mnode_t *nodes;

	int			numtexinfo;
	mtexinfo_t *texinfo;

	int			numsurfaces;
	msurface_t *surfaces;

	int	 numsurfedges;
	int *surfedges;

	int			 numclipnodes;
	mclipnode_t *clipnodes; // johnfitz -- was dclipnode_t

	int	 nummarksurfaces;
	int *marksurfaces;

	soa_aabb_t	*soa_leafbounds;
	byte		*surfvis;
	soa_plane_t *soa_surfplanes;

	hull_t hulls[MAX_MAP_HULLS];
	/* The solid parts of the first hull as convex pieces, for moving boxes of
	 * sizes the other hulls were not cut for: made when first wanted. */
	struct boxw_s *box_world;
	qboolean	   box_world_tried;
	/* Its cutouts' faces and the solid they bound, for collision (world_cutout.c); NULL for none. */
	struct cutout_world_s *cutout_world;
	qboolean			   cutout_world_tried;

	int			numtextures;
	texture_t **textures;
	int			texofs[TEXTYPE_COUNT + 1]; // index of first texture of the given type in the usedtextures array
	int		   *usedtextures;

	byte		*visdata;
	byte		*lightdata;
	char		*entities;
	unsigned int entities_crc; // entities lump CRC16

	qboolean viswarn;	 // for Mod_DecompressVis()
	qboolean bogus_tree; // BSP node tree doesn't visit nummodelsurfaces surfaces

	int bspversion;
	int contentstransparent; // spike -- added this so we can disable glitchy wateralpha where its not supported.

	int combined_deps; // contains index into brush_deps_data[] with used warp and lightmap textures
	int used_specials; // contains SURF_DRAWSKY, SURF_DRAWTURB, SURF_DRAWWATER, SURF_DRAWLAVA, SURF_DRAWSLIME, SURF_DRAWTELE flags if used by any surf

	int *water_surfs; // worldmodel only: list of surface indices with SURF_DRAWTURB flag of transparent types
	int	 used_water_surfs;
	int	 water_surfs_specials; // which surfaces are in water_surfs (SURF_DRAWWATER, SURF_DRAWLAVA, SURF_DRAWSLIME, SURF_DRAWTELE) to track transparency changes

	//
	// additional model data
	//
	byte *extradata[PV_SIZE]; // only access through Mod_Extradata

	// Ray tracing
	VkAccelerationStructureKHR blas;
	VkBuffer				   buffer;
	VkDeviceAddress			   address;
} qmodel_t;

//============================================================================

void	  Mod_Init (void);
void	  Mod_ClearAll (void);
void	  Mod_ResetAll (void); // for gamedir changes (Host_Game_f)
qmodel_t *Mod_ForName (const char *name, qboolean crash);
qboolean  Mod_Reload (const char *name);
/* Reading a loaded model's file again without losing it (model_reload.c). Mod_LoadAgain reads it into a model of its
 * own, or gives NULL and why when it would not load, leaving `mod` as it was; Mod_ReplaceWith then puts that in place of
 * what `mod` had and frees the old, or Mod_DiscardLoaded frees it unused. Main thread, between frames. */
qmodel_t *Mod_LoadAgain (const qmodel_t *mod, char *why, size_t why_size);
void	  Mod_ReplaceWith (qmodel_t *mod, qmodel_t *fresh);
void	  Mod_DiscardLoaded (qmodel_t *fresh);
void	 *Mod_Extradata_CheckSkin (qmodel_t *mod, int skinnum);
void	 *Mod_Extradata_Exact (qmodel_t *mod, int skinnum);
void	 *Mod_Extradata (qmodel_t *mod);
void	  Mod_TouchModel (const char *name);
void	  Mod_RefreshSkins_f (cvar_t *var);

mleaf_t *Mod_PointInLeaf (float *p, qmodel_t *model);
byte	*Mod_LeafPVS (mleaf_t *leaf, qmodel_t *model);
byte	*Mod_NoVisPVS (qmodel_t *model);

void Mod_SetExtraFlags (qmodel_t *mod);

size_t	 Mod_SanitizeMapDescription (char *dst, size_t dstsize, const char *src);
qboolean Mod_LoadMapDescription (char *desc, size_t maxchars, const char *map);

#endif // __MODEL__
