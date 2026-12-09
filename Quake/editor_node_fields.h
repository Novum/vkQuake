/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The fields of a node the editor lets one type: the node's name and parent,
 * and each component's values, by a key such as "joint.axis". Each is read as
 * text and set from text, checked first: a refusal changes nothing and says
 * why. Setting a field of a component the node does not have gives it that
 * component, with its defaults, first. Nothing here depends on the engine;
 * the undo history is EditorNodeUI_SetField's (editor_node_ui.h).
 *
 *   name                  a word, unique among the nodes
 *   parent                a node's id or name, or "none"; never a loop
 *   transform.origin      x y z            transform.angles   pitch yaw roll
 *   interactable.kind     a word           interactable.prompt any text
 *   interactable.strength >= 0
 *   joint.type            revolute | prismatic | fixed
 *   joint.axis            x y z, not zero; made unit length
 *   joint.anchor          x y z, from the node's origin
 *   joint.limits          lower upper, degrees in [-180, 180], lower <= upper;
 *                         turns enable_limit on if lower < upper, off if equal
 *   joint.enable_limit    1 | 0 (yes/no, true/false, on/off)
 *   joint.mass            kg >= 0 (0: the server's default)
 *   joint.damping         >= 0 (0: the server's default)
 *   joint.stop_player     off | limits | always. off (the default): walking
 *                         into it pushes it. limits: it stops the player when
 *                         that push would drive it past a limit, and is pushed
 *                         otherwise. always: it stops the player. 1 and on are
 *                         always; 0 is off. A fixed joint always stops.
 *   model.path            a model path, or nothing
 *   model.mins, model.maxs  x y z; mins <= maxs on each axis unless the other
 *                         is unsaid (all zero)
 *   geometry.ref          "worldspawn", "*N", or a brush or group's name
 *   qs.<Component>.<field>  a field of a component the map's script declares:
 *                         a number, 1 or 0, x y z, a targetname (or nothing,
 *                         the world), or any text for a string. Setting one
 *                         of a component the node has not got gives it that
 *                         component, with the script's defaults, first.
 * "origin" and "angles" are short for the transform's. */
#ifndef QUIVER_EDITOR_NODE_FIELDS_H
#define QUIVER_EDITOR_NODE_FIELDS_H

#include "editor_node.h"

typedef struct
{
	const char			   *key, *label, *hint;
	editor_component_type_t component; /* EDITOR_COMP_NONE: the node's own */
} editor_node_field_t;

size_t					   EditorNodeFields_Count (void);
const editor_node_field_t *EditorNodeFields_At (size_t index);
/* The field of a key (or its short name); NULL if there is none. */
const editor_node_field_t *EditorNodeFields_Find (const char *key);

/* Whether the node has the field: its own always, a component's if it has
 * the component. */
bool EditorNodeFields_Has (const editor_document_t *doc, editor_node_id_t id, const editor_node_field_t *field);
/* The field as text, as it would be typed. False if the node or field is not
 * there (out is then empty). */
bool EditorNodeFields_Get (const editor_document_t *doc, editor_node_id_t id, const char *key, char *out, size_t size);
/* Sets the field from text. False, the document unchanged and `error` given
 * the reason, if the text is not right for it. `note`, if not NULL, is given
 * what was done besides (a component added, an axis made unit length) or "". */
bool EditorNodeFields_Set (editor_document_t *doc, editor_node_id_t id, const char *key, const char *text, char *error, size_t error_size,
	char *note, size_t note_size);

#endif
