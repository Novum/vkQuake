/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Small retained-mode UI tree. Independent of the renderer and window system. */
#ifndef QUIVER_UI_CONTROL_H
#define QUIVER_UI_CONTROL_H

#include <stdbool.h>
#include <stddef.h>

typedef struct ui_context_s ui_context_t;
typedef struct ui_control_s ui_control_t;
typedef struct { float x, y, width, height; } ui_rect_t;
typedef struct { float left, top, right, bottom; } ui_edges_t;
typedef struct { float r, g, b, a; } ui_color_t;

typedef enum {
    UI_ROOT, UI_PANEL, UI_LABEL, UI_BUTTON, UI_CHECKBOX, UI_HBOX, UI_VBOX, UI_LINE_EDIT, UI_SCROLL, UI_POPUP, UI_CUSTOM,
    /* A scrolling list of text rows with one selected. */
    UI_LIST,
    /* A row of menus. Each UI_MENU child shows its text as a title in the row;
     * its own children, UI_MENU_ITEM and UI_SEPARATOR, form the dropdown. A
     * UI_MENU outside a menu bar has no title and opens with UI_OpenMenuAt. */
    UI_MENU_BAR, UI_MENU, UI_MENU_ITEM, UI_SEPARATOR,
    UI_KIND_COUNT
} ui_kind_t;
typedef enum { UI_MOUSE_STOP, UI_MOUSE_PASS, UI_MOUSE_IGNORE } ui_mouse_filter_t;
typedef enum {
    UI_EVENT_MOUSE_ENTER, UI_EVENT_MOUSE_EXIT, UI_EVENT_MOUSE_MOVE,
    UI_EVENT_MOUSE_DOWN, UI_EVENT_MOUSE_UP, UI_EVENT_KEY_DOWN, UI_EVENT_KEY_UP,
    UI_EVENT_FOCUS_IN, UI_EVENT_FOCUS_OUT
} ui_event_type_t;
typedef enum { UI_KEY_TAB = 1, UI_KEY_ENTER, UI_KEY_SPACE, UI_KEY_LEFT, UI_KEY_RIGHT, UI_KEY_UP, UI_KEY_DOWN,
    UI_KEY_HOME, UI_KEY_END, UI_KEY_BACKSPACE, UI_KEY_DELETE, UI_KEY_ESCAPE, UI_KEY_PAGE_UP, UI_KEY_PAGE_DOWN } ui_key_t;
typedef struct {
    ui_event_type_t type;
    float x, y;
    int button, key;
    bool shift;
} ui_event_t;
typedef struct {
    ui_color_t panel, text, button, button_hover, button_pressed, button_disabled, focus, check;
    float padding, spacing, glyph_width, line_height;
    /* A checked button; the selected list row; disabled and secondary text;
     * separators and outlines; the tooltip box; and the shade drawn over
     * everything behind a modal popup (alpha 0 turns it off). */
    ui_color_t button_checked, selection, text_dim, outline, tooltip, dim;
} ui_theme_t;
typedef struct {
    /* Backends must clip each primitive to clip. Coordinates are in pixels. */
    void (*rect)(void *user, ui_rect_t rect, ui_rect_t clip, ui_color_t color);
    void (*text)(void *user, float x, float y, const char *text, ui_rect_t clip, ui_color_t color);
    /* Optional. Advance width in pixels of the first length bytes of text, which
     * always end on a UTF-8 boundary. When absent, every glyph is
     * theme.glyph_width wide. Must agree with what text() draws. */
    float (*text_width)(void *user, const char *text, size_t length);
    /* Optional. Draw a picture, which the host knows by a number it chose,
     * to fill rect. Used by lists shown as grids. */
    void (*image)(void *user, int image, ui_rect_t rect, ui_rect_t clip);
} ui_renderer_t;
typedef void (*ui_action_fn)(ui_control_t *control, void *user);
/* Draw a custom control in pixel coordinates. Drawing must honor clip. */
typedef void (*ui_draw_fn)(ui_control_t *control, ui_rect_t rect, ui_rect_t clip, void *user);
/* Return true to consume the event. PASS bubbles to the parent; STOP consumes. */
typedef bool (*ui_event_fn)(ui_control_t *control, const ui_event_t *event, void *user);

ui_theme_t UI_DefaultTheme(void);
ui_context_t *UI_Create(const ui_theme_t *theme, const ui_renderer_t *renderer, void *renderer_user);
/* Safe from input/action/render callbacks: freeing is deferred until the
 * outermost dispatch returns, after which the context pointer is invalid. */
void UI_Destroy(ui_context_t *context);
ui_control_t *UI_Root(ui_context_t *context);
/* The context a control belongs to; NULL for NULL or a removed control. */
ui_context_t *UI_GetContext(const ui_control_t *control);
ui_control_t *UI_Add(ui_control_t *parent, ui_kind_t kind, const char *text);
/* Removes the complete subtree. Safe from an event/action callback. */
void UI_Remove(ui_control_t *control);
bool UI_Reparent(ui_control_t *control, ui_control_t *new_parent);
/* Each edge is parent-origin + parent-size*anchor + offset. */
void UI_SetRect(ui_control_t *control, ui_edges_t anchors, ui_edges_t offsets);
void UI_SetMinSize(ui_control_t *control, float width, float height);
void UI_SetExpand(ui_control_t *control, bool horizontal, bool vertical);
void UI_SetPadding(ui_control_t *control, float padding);
void UI_SetSpacing(ui_control_t *control, float spacing);
void UI_SetVisible(ui_control_t *control, bool visible);
void UI_SetEnabled(ui_control_t *control, bool enabled);
/* The control's own flags, whatever its ancestors are. A popup is visible
 * exactly while it is open. */
bool UI_IsEnabled(const ui_control_t *control);
bool UI_IsVisible(const ui_control_t *control);
void UI_SetClipChildren(ui_control_t *control, bool clip);
/* Scroll offsets are positive pixels from the top-left of scroll content. */
void UI_SetScroll(ui_control_t *control, float x, float y);
void UI_GetScroll(const ui_control_t *control, float *x, float *y);
/* Scrolls the innermost scroll container under the pointer; positive dy
 * moves content upward. Modal popups also consume scroll outside themselves. */
bool UI_Scroll(ui_context_t *context, float x, float y, float dx, float dy);
/* Popups are initially hidden. Modal popups stack, block background input,
 * close with Escape, and restore the prior focus on close. */
bool UI_OpenPopup(ui_control_t *popup, bool modal);
void UI_ClosePopup(ui_control_t *popup);
void UI_SetPopupCloseOnOutside(ui_control_t *popup, bool enabled);
ui_control_t *UI_GetModal(const ui_context_t *context);
/* True when Escape should be routed here, including a pending key release. */
bool UI_CanCancel(const ui_context_t *context);
void UI_SetMouseFilter(ui_control_t *control, ui_mouse_filter_t filter);
void UI_SetFocusable(ui_control_t *control, bool focusable);
bool UI_SetText(ui_control_t *control, const char *text);
const char *UI_GetText(const ui_control_t *control);
/* A checkbox flips when activated. A button or menu item only shows the
 * state it is given: a lit button, or a mark beside the menu item. */
void UI_SetChecked(ui_control_t *control, bool checked);
bool UI_IsChecked(const ui_control_t *control);
/* Secondary text drawn right-aligned in a menu item, such as its shortcut. */
bool UI_SetDetail(ui_control_t *control, const char *text);
const char *UI_GetDetail(const ui_control_t *control);
/* Shown beside the pointer after it rests on the control or a descendant
 * without a tooltip of its own. Needs UI_SetTime; NULL or "" removes it. */
bool UI_SetTooltip(ui_control_t *control, const char *text);
/* The control whose tooltip is showing now, or NULL. */
ui_control_t *UI_GetTooltip(const ui_context_t *context);
/* The current time in seconds, for tooltips and list double-clicks. Call it
 * before routing input each frame. Without it tooltips never appear and a
 * second click on the selected list row always activates it. */
void UI_SetTime(ui_context_t *context, double seconds);

/* Lists. Selecting by pointer or keyboard calls the changed callback; a
 * double-click or Enter calls the action. UI_ListSelect scrolls the row into
 * view and calls nothing; -1 clears the selection. */
void UI_ListClear(ui_control_t *list);
bool UI_ListAdd(ui_control_t *list, const char *text);
/* A row with secondary text drawn right-aligned, such as a shortcut. */
bool UI_ListAddDetail(ui_control_t *list, const char *text, const char *detail);
const char *UI_ListDetail(const ui_control_t *list, size_t index);
size_t UI_ListCount(const ui_control_t *list);
const char *UI_ListItem(const ui_control_t *list, size_t index);
int UI_ListSelected(const ui_control_t *list);
void UI_ListSelect(ui_control_t *list, int index);
/* A list can show its items as a grid of cells instead of rows: as many
 * columns as fit its width, each cell a picture with the item's text below.
 * The arrow keys then move between cells in both directions. A width or
 * height of zero goes back to rows. */
void UI_ListSetGrid(ui_control_t *list, float cell_width, float cell_height);
/* An item with a picture for the grid: the renderer's image callback gets
 * the number. Zero is no picture. */
bool UI_ListAddImage(ui_control_t *list, const char *text, int image);
int UI_ListImage(const ui_control_t *list, size_t index);
/* The item under a point, or -1: for a host that shows something about it. */
int UI_ListItemAt(const ui_control_t *list, float x, float y);

/* Menus. A press on a title in a menu bar opens its dropdown and a second
 * closes it; while one is open, moving onto another title switches to it.
 * An open menu is modal: it takes all input, closes on Escape or a press
 * outside it, and Up/Down, Left/Right and Enter work it from the keyboard.
 * Activating an item closes the menu, then calls the item's action. */
bool UI_OpenMenu(ui_control_t *menu);
/* Opens the dropdown with its top-left corner at a point, for context menus. */
bool UI_OpenMenuAt(ui_control_t *menu, float x, float y);
void UI_CloseMenu(ui_control_t *menu);
bool UI_IsMenuOpen(const ui_control_t *menu);

/* A modal dialog: a popup centred in parent with a title, a body to fill
 * and a row of buttons along the bottom, right-aligned. It starts hidden;
 * open it with UI_OpenPopup(dialog.popup, true). It does not close on an
 * outside click. */
typedef struct { ui_control_t *popup, *title, *body, *buttons; } ui_dialog_t;
bool UI_AddDialog(ui_control_t *parent, const char *title, float width, float height, ui_dialog_t *dialog);
ui_control_t *UI_AddDialogButton(const ui_dialog_t *dialog, const char *text, ui_action_fn action, void *user);
void UI_SetAction(ui_control_t *control, ui_action_fn action, void *user);
/* LINE_EDIT invokes changed after a text edit and action on Enter. */
void UI_SetChanged(ui_control_t *control, ui_action_fn changed, void *user);
/* Called after built-in drawing and before child controls are drawn. */
void UI_SetDraw(ui_control_t *control, ui_draw_fn draw, void *user);
void UI_SetEvent(ui_control_t *control, ui_event_fn handler, void *user);
void UI_SetTheme(ui_context_t *context, const ui_theme_t *theme);
ui_rect_t UI_GetRect(const ui_control_t *control);
ui_control_t *UI_GetFocus(const ui_context_t *context);
ui_control_t *UI_GetHover(const ui_context_t *context);
bool UI_WantsText(const ui_context_t *context);
void UI_Focus(ui_context_t *context, ui_control_t *control);
void UI_Layout(ui_context_t *context, float width, float height);
void UI_Draw(ui_context_t *context);
bool UI_MouseMove(ui_context_t *context, float x, float y);
/* Buttons 1 through 8 retain their press target until their matching release. */
bool UI_MouseButton(ui_context_t *context, int button, bool down, float x, float y);
bool UI_Key(ui_context_t *context, ui_key_t key, bool down, bool shift);
/* UTF-8 text input for the focused LINE_EDIT; rejects invalid/control text. */
bool UI_TextInput(ui_context_t *context, const char *utf8);

#endif
