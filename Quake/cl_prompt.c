/* SPDX-License-Identifier: GPL-2.0-or-later */
/* An interactable's prompt, drawn over it. A listen server reads the words
 * from the server (sv_node_loader.h); a remote client has nothing to read. */
#include "quakedef.h"
#include "sv_node_loader.h"
#include "sv_dialogue.h"

/* The key bound to +use, or nothing. A single letter is shown as a capital. */
static void CL_Prompt_UseKey (char *out, size_t size)
{
	out[0] = 0;
	for (int i = 0; i < MAX_KEYS; ++i)
	{
		if (!keybindings[i] || strcmp (keybindings[i], "+use")) continue;
		const char *name = Key_KeynumToString (i);
		if (!name || !name[0] || !strcmp (name, "<UNKNOWN KEYNUM>")) continue;
		q_strlcpy (out, name, size);
		if (out[0] && !out[1] && out[0] >= 'a' && out[0] <= 'z') out[0] -= 32;
		return;
	}
}

/* Where a point is on the view, in canvas pixels (y down). False when it is
 * behind the eye or well off the screen. The projection's y is already down. */
static qboolean CL_Prompt_Project (const vec3_t at, float *x, float *y)
{
	const float *m = vulkan_globals.view_projection_matrix;
	float		 clip[4];
	for (int i = 0; i < 4; ++i)
		clip[i] = m[i] * at[0] + m[4 + i] * at[1] + m[8 + i] * at[2] + m[12 + i];
	if (!(clip[3] > 0.05f)) return false;
	const float ndc_x = clip[0] / clip[3], ndc_y = clip[1] / clip[3];
	if (fabsf (ndc_x) > 1.05f || fabsf (ndc_y) > 1.05f) return false;
	const vrect_t *v = &r_refdef.vrect;
	*x = v->x + (ndc_x * 0.5f + 0.5f) * (float)v->width;
	*y = v->y + (ndc_y * 0.5f + 0.5f) * (float)v->height;
	return true;
}

void CL_Prompt_Draw (cb_context_t *cbx)
{
	if (!sv.active || cls.state != ca_connected || cl.intermission || key_dest != key_game) return;
	if (cl.viewentity < 1 || CL_Dialogue_Showing ()) return;
	if (r_refdef.vrect.width < 1 || r_refdef.vrect.height < 1) return;

	sv_node_prompt_t prompts[SV_NODE_PROMPTS];
	const int		 count = SV_NodeLoader_Prompts (r_refdef.vieworg, cl.viewentity, prompts, SV_NODE_PROMPTS);
	if (!count) return;

	char key[32];
	CL_Prompt_UseKey (key, sizeof (key));
	const float scale = (float)glheight / 720.0f;
	const float size = 20.0f * scale;
	GL_SetCanvas (cbx, CANVAS_DEFAULT);

	/* Far ones first, so a nearer label is drawn over them. */
	for (int i = count - 1; i >= 0; --i)
	{
		float x, y;
		/* Above it when that point is on the screen; otherwise on it, which
		 * is what a door fills the view with when the player stands at it. */
		if (!CL_Prompt_Project (prompts[i].at, &x, &y) && !CL_Prompt_Project (prompts[i].center, &x, &y)) continue;
		char shown[96];
		if (key[0]) q_snprintf (shown, sizeof (shown), "[%s]  %s", key, prompts[i].text);
		else q_strlcpy (shown, prompts[i].text, sizeof (shown));
		const float wide = Draw_UITextWidth (shown, strlen (shown), size);
		const float high = Draw_UILineHeight (size);
		float		alpha = 1.0f;
		if (prompts[i].distance > SV_NODE_PROMPT_REACH * 0.5f)
			alpha = 1.0f - (prompts[i].distance - SV_NODE_PROMPT_REACH * 0.5f) / (SV_NODE_PROMPT_REACH * 0.5f);
		if (!(alpha > 0.05f)) continue;
		const float left = floorf (x - wide * 0.5f);
		const float top = floorf (y - high - 6.0f * scale);
		const float pad = 7.0f * scale;
		Draw_FillRGBA (cbx, left - pad, top - pad * 0.4f, wide + pad * 2.0f, high + pad, 0.02f, 0.02f, 0.03f, 0.72f * alpha);
		Draw_UIText (cbx, left, top, size, shown, NULL, 0.96f, 0.94f, 0.88f, alpha);
	}
}
