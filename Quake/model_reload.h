/* MD5 models read again when their files change (docs/model-reload.md).
 *
 * Every MD5 model the engine has loaded from a file of its own (not from a pak)
 * is watched: its .md5mesh and .md5anim, its skins' pictures, and its
 * materials' files and pictures. Once what changed has been left alone for half
 * a second, the model is read again in place: whatever has it, entities and
 * static models alike, is drawn with the new one where it was. A file that will
 * not load leaves the model as it was. A compiled static model's collision is
 * made again from the new shape. model_hotreload 0 turns the watching off;
 * model_reload reads models again whenever asked. */
#ifndef QUIVER_MODEL_RELOAD_H
#define QUIVER_MODEL_RELOAD_H

struct qmodel_s;

void ModelReload_Init (void);
/* Each host frame, on the main thread, outside the screen's update. */
void ModelReload_Frame (void);
/* Read a loaded model's file again now (Mod_Reload). False, with why, when it would not load, or would not do for
 * where it is used: it is then left as it was. */
qboolean ModelReload_Model (struct qmodel_s *mod, char *why, size_t why_size);

#endif
