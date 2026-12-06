/* Characters: their text read and written, and a model built from parts. No engine. */
#undef NDEBUG
#include "character.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Files kept in memory: what the builder reads, and what it writes. */
typedef struct
{
	char   path[160];
	char  *data;
	size_t size;
} file_t;
static file_t disk[128];
static int	  disk_count, refuse_writes;

static file_t *find (const char *path)
{
	for (int i = 0; i < disk_count; ++i)
		if (!strcmp (disk[i].path, path)) return &disk[i];
	return NULL;
}
static void put (const char *path, const char *data, size_t size)
{
	file_t *file = find (path);
	if (!file)
	{
		assert (disk_count < 128);
		file = &disk[disk_count++];
		snprintf (file->path, sizeof (file->path), "%s", path);
	}
	else
		free (file->data);
	file->data = malloc (size + 1);
	memcpy (file->data, data, size);
	file->data[size] = 0;
	file->size = size;
}
static void text (const char *path, const char *data)
{
	put (path, data, strlen (data));
}
static void forget (const char *path)
{
	file_t *file = find (path);
	assert (file);
	free (file->data);
	*file = disk[--disk_count];
}
static void *disk_read (void *user, const char *path, size_t *size)
{
	(void)user;
	const file_t *file = find (path);
	if (!file) return NULL;
	char *copy = malloc (file->size + 1);
	memcpy (copy, file->data, file->size + 1);
	if (size) *size = file->size;
	return copy;
}
static void disk_release (void *user, void *data)
{
	(void)user;
	free (data);
}
static bool disk_write (void *user, const char *path, const void *data, size_t size)
{
	(void)user;
	if (refuse_writes) return false;
	put (path, data, size);
	return true;
}
static const character_files_t files = {disk_read, disk_release, disk_write, NULL, NULL, NULL};

/* A stand-in for colouring a picture: the colour written before what the picture was. */
static int	 cannot_tint;
static void *fake_tinted (void *user, const void *picture, size_t size, const float colour[3], size_t *out_size)
{
	(void)user;
	if (cannot_tint) return NULL;
	char *out = malloc (size + 64);
	const int head = snprintf (out, 64, "%g %g %g:", colour[0], colour[1], colour[2]);
	memcpy (out + head, picture, size);
	out[head + (int)size] = 0;
	*out_size = (size_t)head + size;
	return out;
}
static void fake_remove (void *user, const char *path)
{
	(void)user;
	if (find (path)) forget (path);
}

static const char *JOINTS = "joints {\n\t\"root\" -1 ( 0 0 0 ) ( 0 0 0 )\n\t\"head\" 0 ( 0 0 8 ) ( 0 0 0 )\n}\n";
static void		   mesh_file (const char *path, const char *joints, const char *first_shader, const char *second_shader)
{
	char data[2048];
	int	 used = snprintf (data, sizeof (data), "MD5Version 10\ncommandline \"\"\n\nnumJoints 2\nnumMeshes %d\n\n%s\nmesh {\n\tshader \"%s\"\n\tnumverts 1\n\tvert 0 ( 0 0 ) 0 1\n"
											   "\tnumtris 0\n\tnumweights 1\n\tweight 0 0 1 ( 0 0 0 )\n}\n",
						 second_shader ? 2 : 1, joints, first_shader);
	if (second_shader) snprintf (data + used, sizeof (data) - (size_t)used, "\nmesh {\n\tshader \"%s\"\n\tnumverts 0\n\tnumtris 0\n\tnumweights 0\n}\n", second_shader);
	text (path, data);
}

static int count (const char *haystack, const char *needle)
{
	int found = 0;
	for (const char *at = haystack; (at = strstr (at, needle)) != NULL; at += strlen (needle))
		++found;
	return found;
}

/* The skeleton's motions for the test of adding and taking away: two poses. */
static bool Character_AddMotions_skeleton (character_t *character)
{
	char error[128];
	return Character_AddSkeletonMotions (character, "pose stand 0\nanim idle 1 2 6 loop\n", error, sizeof (error));
}

int main (void)
{
	static character_t c, again;
	char			   error[256] = "";

	/* A character's text is read, and written back as it was read. */
	const char *wren = "# a physicist\n"
					   "name \"Dr. Wren Halloran\"\n"
					   "skeleton parts/human\n"
					   "skin 0.9 0.75 0.5\n"
					   "part head parts/head_round\n"
					   "part hair parts/hair_bob tint 0.5 0.25 0.125\n"
					   "part top parts/top_coat   # with its hands\n"
					   "expression smile\n"
					   "expression afraid\n"
					   "pose lean 2\n"
					   "anim fidget 1 2 8 loop\n";
	assert (Character_Parse (&c, wren, error, sizeof (error)));
	assert (!strcmp (c.name, "Dr. Wren Halloran") && !strcmp (c.skeleton, "parts/human") && c.skin[2] == 0.5f);
	assert (c.part_count == 3 && !strcmp (c.parts[1].slot, "hair") && !strcmp (c.parts[1].mesh, "parts/hair_bob") && c.parts[1].tint[1] == 0.25f && c.parts[2].tint[0] == 1);
	assert (c.expression_count == 3 && Character_Expression (&c, "neutral") == 0 && Character_Expression (&c, "afraid") == 2 && Character_Expression (&c, "glad") == -1);
	assert (c.motion_count == 2 && c.own_motions == 2 && Character_Motion (&c, "lean")->first == 2 && Character_Motion (&c, "lean")->last == 2);
	const character_motion_t *fidget = Character_Motion (&c, "fidget");
	assert (fidget && fidget->first == 1 && fidget->last == 2 && fidget->rate == 8 && fidget->loop && !Character_Motion (&c, "dance"));
	char written[2048];
	assert (Character_Write (&c, written, sizeof (written)) == strlen (written));
	assert (Character_Parse (&again, written, error, sizeof (error)) && !memcmp (&c, &again, sizeof (c)));
	char cut[16];
	assert (Character_Write (&c, cut, sizeof (cut)) == strlen (written) && strlen (cut) == 15 && !strncmp (cut, written, 15));

	/* Text that is not a character says why, and where. */
	static const struct
	{
		const char *text, *why;
	} wrong[] = {
		{"part head parts/a\npart head parts/b\n", "line 2: there is a part in the slot head already"},
		{"part head\n", "line 1: expected: part slot path [tint r g b]"},
		{"part head ../secrets\n", "line 1: expected: part slot path"},
		{"part head /etc/passwd\n", "line 1: expected: part slot path"},
		{"part head parts/a tint 1 2\n", "line 1: expected: part slot path"},
		{"\n\nexpression neutral\n", "line 3: there is an expression called neutral already"},
		{"expression two words\n", "line 1: expected: expression name"},
		{"pose lean\n", "line 1: expected: pose name frame"},
		{"pose lean 1\nanim lean 1 2 5\n", "line 2: there is a pose or an animation called lean already"},
		{"anim back 5 2 10\n", "line 1: expected: anim name first last rate [loop], with last not before first"},
		{"anim odd 1 2 10 twice\n", "line 1: expected: anim name"},
		{"name \"unclosed\n", "line 1: a quote is not closed"},
		{"hat on\n", "line 1: not understood: hat"},
		{"skin 1 1\n", "line 1: not understood: skin"},
	};
	for (size_t i = 0; i < sizeof (wrong) / sizeof (wrong[0]); ++i)
	{
		error[0] = 0;
		assert (!Character_Parse (&again, wrong[i].text, error, sizeof (error)));
		if (!strstr (error, wrong[i].why)) fprintf (stderr, "expected \"%s\", got \"%s\"\n", wrong[i].why, error);
		assert (strstr (error, wrong[i].why));
	}

	/* Parts are put in slots, changed and taken out. */
	assert (Character_SetPart (&c, "legs", "parts/legs_skirt") && c.part_count == 4 && Character_Part (&c, "legs")->tint[0] == 1);
	assert (Character_SetPart (&c, "hair", "parts/hair_long") && c.part_count == 4 && !strcmp (Character_Part (&c, "hair")->mesh, "parts/hair_long") &&
			Character_Part (&c, "hair")->tint[0] == 0.5f);
	assert (Character_SetPart (&c, "legs", NULL) && c.part_count == 3 && !Character_Part (&c, "legs") && !strcmp (c.parts[2].slot, "top"));
	assert (!Character_SetPart (&c, "two words", "parts/x") && !Character_SetPart (&c, "hat", "../x") && c.part_count == 3);
	assert (Character_SetPart (&c, "hair", "parts/hair_bob"));

	/* Faces and motions added and taken away. */
	{
		static character_t f;
		character_motion_t m;
		assert (Character_Parse (&f, "skeleton parts/human\nexpression smile\npose lean 2\n", error, sizeof (error)));
		assert (Character_AddMotions_skeleton (&f));
		assert (Character_AddExpression (&f, "wink") && f.expression_count == 3 && Character_Expression (&f, "wink") == 2);
		assert (!Character_AddExpression (&f, "wink") && !Character_AddExpression (&f, "two words") && !Character_AddExpression (&f, ""));
		assert (!Character_RemoveExpression (&f, 0) && Character_RemoveExpression (&f, 1) && f.expression_count == 2 && Character_Expression (&f, "wink") == 1);
		/* A motion as a line has it; a bad one is not one. */
		assert (Character_ParseMotion ("shrug 4", &m) && m.first == 4 && m.last == 4 && !m.loop);
		assert (Character_ParseMotion ("pace 3 9 12 loop", &m) && m.first == 3 && m.last == 9 && m.rate == 12 && m.loop);
		assert (!Character_ParseMotion ("pace 9 3 12", &m) && !Character_ParseMotion ("pace", &m) && !Character_ParseMotion ("pace 1 2", &m) && !Character_ParseMotion ("a b c d e f", &m));
		/* Added among its own, before the skeleton's; one of the same name as the skeleton's stands in for it. */
		assert (f.motion_count == 3 && f.own_motions == 1);
		assert (Character_AddMotion (&f, &m) && f.own_motions == 2 && f.motion_count == 4 && !strcmp (f.motions[1].name, "pace"));
		assert (Character_ParseMotion ("idle 0", &m) && Character_AddMotion (&f, &m) && f.own_motions == 3 && f.motion_count == 4 && Character_Motion (&f, "idle")->last == 0);
		assert (!Character_AddMotion (&f, &m) && Character_ParseMotion ("lean 9", &m) && !Character_AddMotion (&f, &m));
		/* Only its own go; and written, only its own are written. */
		assert (!Character_RemoveMotion (&f, 3) && Character_RemoveMotion (&f, 0) && f.own_motions == 2 && !Character_Motion (&f, "lean"));
		char out[512];
		Character_Write (&f, out, sizeof (out));
		assert (strstr (out, "anim pace 3 9 12 loop") && strstr (out, "pose idle 0") && !strstr (out, "stand") && strstr (out, "expression wink") && !strstr (out, "smile"));
	}

	/* The skeleton's poses belong to the character too, but not over its own, and are not written as its own. */
	text ("characters/wren.chr", wren);
	text ("parts/human.poses", "# poses\npose stand 0\npose lean 9\nanim idle 1 2 6 loop\n");
	assert (Character_Load (&c, "characters/wren", &files, error, sizeof (error)));
	assert (c.motion_count == 4 && c.own_motions == 2 && Character_Motion (&c, "lean")->first == 2 && Character_Motion (&c, "stand")->first == 0 && Character_Motion (&c, "idle")->loop);
	Character_Write (&c, written, sizeof (written));
	assert (!strstr (written, "stand") && !strstr (written, "idle") && strstr (written, "pose lean 2"));
	text ("parts/human.poses", "part head parts/x\n");
	assert (!Character_Load (&again, "characters/wren", &files, error, sizeof (error)) && strstr (error, "parts/human.poses: line 1: a skeleton's file has only poses"));
	assert (!Character_Load (&again, "characters/nobody", &files, error, sizeof (error)) && strstr (error, "characters/nobody.chr is not there"));
	text ("parts/human.poses", "pose stand 0\nanim idle 1 2 6 loop\n");

	/* Building: one model of all the parts' meshes, each under the character's name, with pictures and materials. */
	mesh_file ("parts/head_round.md5mesh", JOINTS, "parts/head_round_skin", NULL);
	/* (Its joints are the same joints, spaced another way and with a number written as a program writes it back.) */
	mesh_file ("parts/hair_bob.md5mesh", "joints {\n  \"root\"  -1 ( 0 0 0 ) ( 0 -0 0 )\n  \"head\" 0  ( 0 0 7.99999952 ) ( 0 0 0 )\n}\n", "parts/hair_bob", NULL);
	mesh_file ("parts/top_coat.md5mesh", JOINTS, "parts/top_coat", "parts/hands_skin");
	text ("parts/human.md5anim", "MD5Version 10\nnumFrames 3\nnumJoints 2\nframeRate 10\n");
	put ("parts/head_round_skin_00_00.png", "FACE\0neutral", 12);
	text ("parts/head_round_skin.smile.png", "FACEsmile");
	text ("parts/hair_bob_00_00.tga", "HAIR");
	text ("parts/top_coat_00_00.png", "COAT");
	text ("parts/top_coat_00_00.openpbr", "// cloth\nspecular_roughness 0.8\n  base_color 0.5 0.5 1\nacoustic cloth");
	text ("parts/hands_skin_00_00.png", "HANDS");
	assert (Character_Load (&c, "characters/wren", &files, error, sizeof (error)));
	const bool built = Character_Build (&c, "characters/wren", &files, error, sizeof (error));
	if (!built) fprintf (stderr, "%s\n", error);
	assert (built);
	const file_t *model = find ("characters/wren.md5mesh");
	assert (model && strstr (model->data, "numJoints 2\nnumMeshes 4\n") && count (model->data, "mesh {") == 4 && count (model->data, "joints {") == 1);
	assert (strstr (model->data, "shader \"characters/wren_head\"") && strstr (model->data, "shader \"characters/wren_hair\"") &&
			strstr (model->data, "shader \"characters/wren_top\"") && strstr (model->data, "shader \"characters/wren_top-2\"") && !strstr (model->data, "parts/"));
	assert (count (model->data, "weight 0 0 1 ( 0 0 0 )") == 3 && strstr (model->data, "\"head\" 0 ( 0 0 8 ) ( 0 0 0 )"));
	assert (find ("characters/wren.md5anim") && !strcmp (find ("characters/wren.md5anim")->data, find ("parts/human.md5anim")->data));
	/* The head has a face for each expression: its own picture where it has no other. Nothing else has more than one. */
	const file_t *face = find ("characters/wren_head_00_00.png");
	assert (face && face->size == 12 && !memcmp (face->data, "FACE\0neutral", 12));
	assert (!strcmp (find ("characters/wren_head_01_00.png")->data, "FACEsmile") && find ("characters/wren_head_02_00.png")->size == 12);
	assert (!find ("characters/wren_head_03_00.png") && !find ("characters/wren_top_01_00.png") && !find ("characters/wren_hair_01_00.tga"));
	assert (!strcmp (find ("characters/wren_hair_00_00.tga")->data, "HAIR") && !strcmp (find ("characters/wren_top-2_00_00.png")->data, "HANDS"));
	/* Skin colours what is skin, on every face; a tint colours the part's other meshes; a part's own material is kept, its base colour multiplied. */
	assert (!strcmp (find ("characters/wren_head_00_00.openpbr")->data, "base_color 0.9 0.75 0.5\n") && !strcmp (find ("characters/wren_head_02_00.openpbr")->data, "base_color 0.9 0.75 0.5\n"));
	assert (!strcmp (find ("characters/wren_top-2_00_00.openpbr")->data, "base_color 0.9 0.75 0.5\n"));
	assert (!strcmp (find ("characters/wren_hair_00_00.openpbr")->data, "base_color 0.5 0.25 0.125\n"));
	assert (!strcmp (find ("characters/wren_top_00_00.openpbr")->data, "// cloth\nspecular_roughness 0.8\nacoustic cloth\nbase_color 0.5 0.5 1\n"));
	/* A part of no colour and no material has none written. */
	c.skin[0] = c.skin[1] = c.skin[2] = 1;
	forget ("characters/wren_top-2_00_00.openpbr");
	assert (Character_Build (&c, "characters/wren", &files, error, sizeof (error)) && !find ("characters/wren_top-2_00_00.openpbr"));

	/* With something that can colour a picture, the colour is in the pictures: each is what it was made of, coloured, and
	 * a PNG whatever it was; the material has only what the part's own had; and a material an earlier build left for a
	 * mesh that has none now is taken away. */
	{
		character_files_t colouring = files;
		colouring.tinted = fake_tinted;
		colouring.remove = fake_remove;
		assert (Character_Load (&c, "characters/wren", &files, error, sizeof (error)));
		assert (find ("characters/wren_hair_00_00.openpbr") && find ("characters/wren_head_01_00.openpbr"));
		assert (Character_Build (&c, "characters/wren", &colouring, error, sizeof (error)));
		assert (!strcmp (find ("characters/wren_hair_00_00.png")->data, "0.5 0.25 0.125:HAIR") && !find ("characters/wren_hair_00_00.openpbr"));
		assert (!strcmp (find ("characters/wren_head_01_00.png")->data, "0.9 0.75 0.5:FACEsmile") && !find ("characters/wren_head_01_00.openpbr"));
		assert (!strcmp (find ("characters/wren_top_00_00.png")->data, "COAT")); /* a part of no colour is as it was */
		assert (!strcmp (find ("characters/wren_top_00_00.openpbr")->data, "// cloth\nspecular_roughness 0.8\n  base_color 0.5 0.5 1\nacoustic cloth\n") ||
				!strcmp (find ("characters/wren_top_00_00.openpbr")->data, "// cloth\nspecular_roughness 0.8\nacoustic cloth\nbase_color 0.5 0.5 1\n"));
		/* A picture that cannot be coloured leaves the colour to the material, as without. */
		cannot_tint = 1;
		assert (Character_Build (&c, "characters/wren", &colouring, error, sizeof (error)));
		assert (!strcmp (find ("characters/wren_hair_00_00.tga")->data, "HAIR") && !strcmp (find ("characters/wren_hair_00_00.openpbr")->data, "base_color 0.5 0.25 0.125\n"));
		cannot_tint = 0;
		forget ("characters/wren_hair_00_00.png");
	}

	/* What cannot be built says why, and writes no model. */
	forget ("characters/wren.md5mesh");
	assert (Character_SetPart (&c, "legs", "parts/legs_none") && !Character_Build (&c, "characters/wren", &files, error, sizeof (error)) &&
			strstr (error, "the part parts/legs_none.md5mesh is not there"));
	mesh_file ("parts/legs_none.md5mesh", "joints {\n\t\"root\" -1 ( 0 0 0 ) ( 0 0 0 )\n\t\"head\" 0 ( 0 0 9 ) ( 0 0 0 )\n}\n", "parts/legs_none", NULL);
	assert (!Character_Build (&c, "characters/wren", &files, error, sizeof (error)) && strstr (error, "the part parts/legs_none is not on the same joints as parts/head_round"));
	mesh_file ("parts/legs_none.md5mesh", JOINTS, "parts/legs_none", NULL);
	assert (!Character_Build (&c, "characters/wren", &files, error, sizeof (error)) && strstr (error, "the part parts/legs_none has no picture parts/legs_none_00_00.png"));
	assert (Character_SetPart (&c, "legs", NULL));
	assert (!find ("characters/wren.md5mesh"));
	text ("parts/human.md5anim", "MD5Version 10\nnumFrames 2\nnumJoints 2\n");
	assert (!Character_Build (&c, "characters/wren", &files, error, sizeof (error)) && strstr (error, "lean is frame 2, and the skeleton parts/human has 2 frames"));
	text ("parts/human.md5anim", "MD5Version 10\nnumFrames 3\nnumJoints 5\n");
	assert (!Character_Build (&c, "characters/wren", &files, error, sizeof (error)) && strstr (error, "the skeleton parts/human has 5 joints and the parts have 2"));
	forget ("parts/human.md5anim");
	assert (!Character_Build (&c, "characters/wren", &files, error, sizeof (error)) && strstr (error, "the skeleton's animation parts/human.md5anim is not there"));
	text ("parts/human.md5anim", "MD5Version 10\nnumFrames 3\nnumJoints 2\n");
	refuse_writes = 1;
	assert (!Character_Build (&c, "characters/wren", &files, error, sizeof (error)) && strstr (error, "could not be written"));
	refuse_writes = 0;
	assert (!Character_Build (&c, "../wren", &files, error, sizeof (error)) && strstr (error, "is not a path a character can be built at"));
	Character_Clear (&again);
	assert (!Character_Build (&again, "characters/empty", &files, error, sizeof (error)) && strstr (error, "the character has no parts"));
	assert (!find ("characters/wren.md5mesh"));
	assert (Character_Build (&c, "characters/wren", &files, error, sizeof (error)) && find ("characters/wren.md5mesh"));

	for (int i = 0; i < disk_count; ++i)
		free (disk[i].data);
	puts ("characters: text read and written, parts in slots, skeleton poses, a model built from parts, and what cannot be");
	return 0;
}
