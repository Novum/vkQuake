/* In-engine source-map editor session. Called from the main thread. */
#ifndef QUAKE_EDITOR_H
#define QUAKE_EDITOR_H

#define EDITOR_PLAYTEST_RENDER_OPTION "-quiver-playtest-render"
#define EDITOR_PLAYTEST_RENDER_CONFIG "quiver_playtest_render.cfg"

void Editor_Init (void);
void Editor_Frame (void);
void Editor_Shutdown (void);
/* An unfocused editor leaves rendering to its scripted playtest. */
qboolean Editor_ShouldRenderFrame (void);
/* Called for F9 events; returns true only while an editor session owns it. */
qboolean Editor_ToggleKey (qboolean down);
/* A model was read again (model_reload.c): its placements' outlines are made again from its new size. */
void Editor_ModelsChanged (void);
#endif
