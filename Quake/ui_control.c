/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ui_control.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define UI_MAX_DEPTH 256
#define UI_MAX_MODALS 32
#define UI_POINTER_BUTTONS 8
#define UI_TOOLTIP_DELAY 0.5
#define UI_DOUBLE_CLICK 0.4
#define UI_LIST_MAX_ITEMS 65536

struct ui_control_s {
    ui_context_t *context;
    ui_control_t *parent, *first, *last, *prev, *next, *garbage_next;
    ui_kind_t kind;
    ui_edges_t anchors, offsets;
    ui_rect_t rect, clip;
    float min_width, min_height, measured_width, measured_height, padding, spacing;
    float scroll_x, scroll_y, scroll_max_x, scroll_max_y;
    char *text,*detail,*tooltip;
    size_t caret;
    /* UI_LIST */
    char **items,**item_details;
    int *item_images;
    float cell_width,cell_height; /* positive: a grid of cells rather than rows */
    size_t item_count,item_capacity;
    int selected,last_click_item;
    double last_click_time;
    /* UI_MENU: whether the dropdown is showing, where, and its measured size. */
    bool open,menu_at;
    float menu_x,menu_y,dropdown_width,dropdown_height;
    ui_rect_t dropdown;
    ui_mouse_filter_t mouse_filter;
    bool visible, enabled, clip_children, focusable, expand_x, expand_y, checked, dead, pressed;
    bool custom_padding, custom_spacing;
    bool popup_close_outside;
    ui_action_fn action;
    void *action_user;
    ui_action_fn changed;
    void *changed_user;
    ui_draw_fn draw;
    void *draw_user;
    ui_event_fn event;
    void *event_user;
};
struct ui_context_s {
    ui_control_t *root, *focus, *hover, *capture[UI_POINTER_BUTTONS], *garbage;
    ui_control_t *modals[UI_MAX_MODALS], *restore_focus[UI_MAX_MODALS];
    unsigned modal_count;
    bool modal_outside_capture[UI_POINTER_BUTTONS], cancelled_capture[UI_POINTER_BUTTONS], popup_escape_capture;
    ui_theme_t theme;
    ui_renderer_t renderer;
    void *renderer_user;
    unsigned dispatch_depth;
    bool destroy_requested;
    double time,hover_since;
    float mouse_x,mouse_y;
    bool tooltip_suppressed;
};

static float nonnegative(float x) { return isfinite(x) && x > 0 ? x : 0; }
static ui_rect_t intersection(ui_rect_t a, ui_rect_t b)
{
    float x=fmaxf(a.x,b.x), y=fmaxf(a.y,b.y);
    float r=fminf(a.x+a.width,b.x+b.width), d=fminf(a.y+a.height,b.y+b.height);
    ui_rect_t o={x,y,fmaxf(0,r-x),fmaxf(0,d-y)};return o;
}
static bool contains(ui_rect_t r,float x,float y)
{ return r.width>0 && r.height>0 && x>=r.x && y>=r.y && x<r.x+r.width && y<r.y+r.height; }
static bool subtree(const ui_control_t *node,const ui_control_t *root)
{ for(;node;node=node->parent)if(node==root)return true;return false; }
static void clear_captures(ui_context_t *c,const ui_control_t *root)
{
    for(int i=0;i<UI_POINTER_BUTTONS;++i)
        if(c->capture[i]&&(!root||subtree(c->capture[i],root))){c->capture[i]->pressed=false;c->capture[i]=NULL;c->cancelled_capture[i]=true;}
}
static bool has_capture(const ui_context_t *c)
{for(int i=0;i<UI_POINTER_BUTTONS;++i)if(c->capture[i])return true;return false;}
/* The children of a menu are its dropdown: absent while the menu is closed. */
static bool in_closed_menu(const ui_control_t *node)
{ return node->parent&&node->parent->kind==UI_MENU&&!node->parent->open; }
static bool effectively_active(const ui_control_t *node)
{ for(;node;node=node->parent)if(node->dead||!node->visible||!node->enabled||in_closed_menu(node))return false;return true; }
static bool effectively_visible(const ui_control_t *node)
{ for(;node;node=node->parent)if(node->dead||!node->visible||in_closed_menu(node))return false;return true; }
static bool is_row(const ui_control_t *n){return n->kind==UI_HBOX||n->kind==UI_MENU_BAR;}
static bool in_menu_bar(const ui_control_t *n){return n->kind==UI_MENU&&n->parent&&n->parent->kind==UI_MENU_BAR;}
/* Popups hide when closed; a menu keeps its title and folds its dropdown. */
static void set_overlay_shown(ui_control_t *n,bool shown){if(n->kind==UI_MENU)n->open=shown;else n->visible=shown;}
/* Strict UTF-8, excluding controls and embedded line breaks. */
static bool valid_line_text(const char *s)
{
    const unsigned char *p=(const unsigned char *)s;size_t length=strlen(s);
    if(length>4096)return false;
    while(*p){unsigned char a=*p++;
        if(a<0x80){if(a<0x20||a==0x7f)return false;continue;}
        if(a>=0xc2&&a<=0xdf){if(p[0]<0x80||p[0]>0xbf)return false;p+=1;continue;}
        if(a>=0xe0&&a<=0xef){unsigned char b=p[0];if(!b)return false;
            if(b<0x80||b>0xbf||(a==0xe0&&b<0xa0)||(a==0xed&&b>0x9f))return false;
            if(p[1]<0x80||p[1]>0xbf)return false;
            p+=2;continue;}
        if(a>=0xf0&&a<=0xf4){unsigned char b=p[0];if(!b)return false;
            if(b<0x80||b>0xbf||(a==0xf0&&b<0x90)||(a==0xf4&&b>0x8f))return false;
            if(!p[1]||p[1]<0x80||p[1]>0xbf||p[2]<0x80||p[2]>0xbf)return false;
            p+=3;continue;}
        return false;
    }
    return true;
}
/* Width of a prefix that ends on a glyph boundary. */
static float text_width(const ui_context_t *c,const char *s,size_t length)
{
    if(!s||!length)return 0;
    if(c->renderer.text_width)return nonnegative(c->renderer.text_width(c->renderer_user,s,length));
    size_t glyphs=0;for(size_t i=0;i<length;++i)if(((unsigned char)s[i]&0xc0)!=0x80)++glyphs;
    return (float)glyphs*nonnegative(c->theme.glyph_width);
}
/* Byte offset of the glyph boundary nearest to x pixels from the text start. */
static size_t text_boundary_at(const ui_context_t *c,const char *s,float x)
{
    size_t best=0,pos=0;float best_error=fabsf(x);
    if(!s||!(x>0))return 0;
    while(s[pos]){
        ++pos;while(((unsigned char)s[pos]&0xc0)==0x80)++pos;
        float width=text_width(c,s,pos),error=fabsf(width-x);
        if(error<=best_error){best=pos;best_error=error;}
        if(width>x)break;
    }
    return best;
}
static void detach(ui_control_t *n)
{
    ui_control_t *p=n->parent;if(!p)return;
    if(n->prev)n->prev->next=n->next;else p->first=n->next;
    if(n->next)n->next->prev=n->prev;else p->last=n->prev;
    n->parent=n->prev=n->next=NULL;
}
static void attach(ui_control_t *p,ui_control_t *n)
{
    n->parent=p;n->prev=p->last;n->next=NULL;
    if(p->last)p->last->next=n;else p->first=n;p->last=n;
}
static void free_tree(ui_control_t *n)
{
    while(n->first){ui_control_t *c=n->first;detach(c);free_tree(c);}
    for(size_t i=0;i<n->item_count;++i){free(n->items[i]);free(n->item_details[i]);}
    free(n->items);free(n->item_details);free(n->item_images);free(n->text);free(n->detail);free(n->tooltip);free(n);
}
static void collect(ui_context_t *c)
{
    if(c->dispatch_depth)return;
    while(c->garbage){ui_control_t *n=c->garbage;c->garbage=n->garbage_next;free_tree(n);}
}
static void begin(ui_context_t *c){++c->dispatch_depth;}
static void end(ui_context_t *c)
{
    --c->dispatch_depth;collect(c);
    if(!c->dispatch_depth&&c->destroy_requested){free_tree(c->root);free(c);}
}
/* Removal/hiding must never leave modal stack entries or saved-focus pointers
 * referring to controls which are about to become inaccessible. */
static void dismiss_subtree_modals(ui_context_t *c,ui_control_t *n)
{
    for(unsigned i=0;i<c->modal_count;++i)if(subtree(c->restore_focus[i],n))c->restore_focus[i]=NULL;
    for(unsigned i=0;i<c->modal_count;++i)if(subtree(c->modals[i],n)){
        ui_control_t *restore=c->restore_focus[i];
        for(unsigned j=i;j<c->modal_count;++j){
            ui_control_t *m=c->modals[j];set_overlay_shown(m,false);
            if(subtree(c->focus,m))c->focus=NULL;
            if(subtree(c->hover,m))c->hover=NULL;
            clear_captures(c,m);
            c->modals[j]=c->restore_focus[j]=NULL;
        }
        c->modal_count=i;
        if(restore&&!subtree(restore,n)&&effectively_active(restore)&&
           (!i||subtree(restore,c->modals[i-1])))c->focus=restore;
        break;
    }
}

ui_theme_t UI_DefaultTheme(void)
{
    ui_theme_t t={0};
    t.panel=(ui_color_t){0.12f,0.13f,0.16f,0.96f};
    t.text=(ui_color_t){0.92f,0.92f,0.92f,1};
    t.button=(ui_color_t){0.24f,0.26f,0.30f,1};
    t.button_hover=(ui_color_t){0.32f,0.35f,0.40f,1};
    t.button_pressed=(ui_color_t){0.16f,0.18f,0.21f,1};
    t.button_disabled=(ui_color_t){0.17f,0.18f,0.20f,0.7f};
    t.focus=(ui_color_t){0.95f,0.75f,0.25f,1};
    t.check=(ui_color_t){0.43f,0.75f,0.48f,1};
    t.padding=4;t.spacing=4;t.glyph_width=8;t.line_height=8;
    t.button_checked=(ui_color_t){0.30f,0.42f,0.58f,1};
    t.selection=(ui_color_t){0.26f,0.38f,0.56f,1};
    t.text_dim=(ui_color_t){0.60f,0.62f,0.66f,1};
    t.outline=(ui_color_t){0.36f,0.38f,0.43f,1};
    t.tooltip=(ui_color_t){0.07f,0.08f,0.10f,0.98f};
    t.dim=(ui_color_t){0,0,0,0.45f};
    return t;
}
ui_context_t *UI_Create(const ui_theme_t *theme,const ui_renderer_t *renderer,void *user)
{
    ui_context_t *c=calloc(1,sizeof(*c));if(!c)return NULL;
    c->theme=theme?*theme:UI_DefaultTheme();if(renderer)c->renderer=*renderer;c->renderer_user=user;
    c->root=calloc(1,sizeof(*c->root));if(!c->root){free(c);return NULL;}
    c->root->context=c;c->root->kind=UI_ROOT;c->root->visible=c->root->enabled=true;
    c->root->clip_children=true;c->root->mouse_filter=UI_MOUSE_IGNORE;return c;
}
void UI_Destroy(ui_context_t *c)
{
    if(!c)return;
    if(c->dispatch_depth){c->destroy_requested=true;return;}
    collect(c);free_tree(c->root);free(c);
}
ui_control_t *UI_Root(ui_context_t *c){return c?c->root:NULL;}
ui_context_t *UI_GetContext(const ui_control_t *n){return n&&!n->dead?n->context:NULL;}
ui_control_t *UI_Add(ui_control_t *p,ui_kind_t kind,const char *text)
{
    if(!p||p->dead||p->context->destroy_requested||kind<=UI_ROOT||kind>=UI_KIND_COUNT)return NULL;
    unsigned depth=0;for(ui_control_t *q=p;q;q=q->parent)if(++depth>=UI_MAX_DEPTH)return NULL;
    ui_control_t *n=calloc(1,sizeof(*n));if(!n)return NULL;
    n->context=p->context;n->kind=kind;n->visible=n->enabled=true;
    n->mouse_filter=(kind==UI_BUTTON||kind==UI_CHECKBOX||kind==UI_LINE_EDIT||kind==UI_SCROLL||kind==UI_POPUP||kind==UI_LIST||
        kind==UI_MENU_BAR||kind==UI_MENU||kind==UI_MENU_ITEM)?UI_MOUSE_STOP:UI_MOUSE_IGNORE;
    n->focusable=kind==UI_BUTTON||kind==UI_CHECKBOX||kind==UI_LINE_EDIT||kind==UI_LIST||kind==UI_MENU_ITEM;
    n->selected=n->last_click_item=-1;
    if(kind==UI_SCROLL)n->clip_children=true;
    if(kind==UI_POPUP){n->visible=false;n->popup_close_outside=true;n->clip_children=true;}
    if(kind==UI_MENU)n->popup_close_outside=true;
    n->padding=n->context->theme.padding;n->spacing=n->context->theme.spacing;
    if(!UI_SetText(n,text?text:"")){free(n);return NULL;}
    attach(p,n);return n;
}
void UI_Remove(ui_control_t *n)
{
    if(!n||n->dead||!n->parent)return;
    ui_context_t *c=n->context;
    dismiss_subtree_modals(c,n);
    if(subtree(c->focus,n))c->focus=NULL;
    if(subtree(c->hover,n))c->hover=NULL;
    clear_captures(c,n);
    detach(n);n->dead=true;n->garbage_next=c->garbage;c->garbage=n;collect(c);
}
static bool fits_depth(const ui_control_t *n,unsigned depth)
{
    if(depth>=UI_MAX_DEPTH)return false;
    for(const ui_control_t *c=n->first;c;c=c->next)if(!fits_depth(c,depth+1))return false;
    return true;
}
bool UI_Reparent(ui_control_t *n,ui_control_t *p)
{
    if(!n||!p||n->dead||p->dead||n->context->destroy_requested||!n->parent||n->context!=p->context||subtree(p,n))return false;
    unsigned depth=0;for(ui_control_t *q=p;q;q=q->parent)if(++depth>=UI_MAX_DEPTH)return false;
    /* Include the moved subtree's depth, so later tree operations remain bounded. */
    if(!fits_depth(n,depth))return false;
    detach(n);attach(p,n);
    ui_context_t *c=n->context;
    for(unsigned i=0;i<c->modal_count;++i)if(!effectively_active(c->modals[i])){dismiss_subtree_modals(c,c->modals[i]);break;}
    if(c->focus&&!effectively_active(c->focus))c->focus=NULL;
    if(c->hover&&!effectively_active(c->hover))c->hover=NULL;
    for(int i=0;i<UI_POINTER_BUTTONS;++i)if(c->capture[i]&&!effectively_active(c->capture[i]))
    {c->capture[i]->pressed=false;c->capture[i]=NULL;c->cancelled_capture[i]=true;}
    return true;
}
void UI_SetRect(ui_control_t *n,ui_edges_t a,ui_edges_t o)
{
    if(!n||n->dead||!isfinite(a.left)||!isfinite(a.top)||!isfinite(a.right)||!isfinite(a.bottom)||
       !isfinite(o.left)||!isfinite(o.top)||!isfinite(o.right)||!isfinite(o.bottom))return;
    n->anchors=a;n->offsets=o;
}
void UI_SetMinSize(ui_control_t *n,float w,float h){if(n&&!n->dead){n->min_width=nonnegative(w);n->min_height=nonnegative(h);}}
void UI_SetExpand(ui_control_t *n,bool x,bool y){if(n&&!n->dead){n->expand_x=x;n->expand_y=y;}}
void UI_SetPadding(ui_control_t *n,float v){if(n&&!n->dead){n->padding=nonnegative(v);n->custom_padding=true;}}
void UI_SetSpacing(ui_control_t *n,float v){if(n&&!n->dead){n->spacing=nonnegative(v);n->custom_spacing=true;}}
static void clear_interaction(ui_control_t *n)
{
    ui_context_t *c=n->context;
    if(subtree(c->focus,n))c->focus=NULL;
    if(subtree(c->hover,n))c->hover=NULL;
    clear_captures(c,n);
    n->pressed=false;
}
void UI_SetVisible(ui_control_t *n,bool v){if(n&&!n->dead){if(!v)dismiss_subtree_modals(n->context,n);n->visible=v;if(!v)clear_interaction(n);}}
void UI_SetEnabled(ui_control_t *n,bool v){if(n&&!n->dead){if(!v)dismiss_subtree_modals(n->context,n);n->enabled=v;if(!v)clear_interaction(n);}}
bool UI_IsEnabled(const ui_control_t *n){return n&&!n->dead&&n->enabled;}
bool UI_IsVisible(const ui_control_t *n){return n&&!n->dead&&n->visible;}
void UI_SetClipChildren(ui_control_t *n,bool v){if(n&&!n->dead)n->clip_children=v;}
void UI_SetScroll(ui_control_t *n,float x,float y)
{
    if(!n||n->dead||n->kind!=UI_SCROLL)return;
    n->scroll_x=nonnegative(x);n->scroll_y=nonnegative(y);
    if(n->context->root->rect.width>0&&n->context->root->rect.height>0)
        UI_Layout(n->context,n->context->root->rect.width,n->context->root->rect.height);
}
void UI_GetScroll(const ui_control_t *n,float *x,float *y)
{
    if(x)*x=n&&!n->dead&&n->kind==UI_SCROLL?n->scroll_x:0;
    if(y)*y=n&&!n->dead&&n->kind==UI_SCROLL?n->scroll_y:0;
}
void UI_SetMouseFilter(ui_control_t *n,ui_mouse_filter_t f){if(n&&!n->dead&&f>=UI_MOUSE_STOP&&f<=UI_MOUSE_IGNORE)n->mouse_filter=f;}
void UI_SetFocusable(ui_control_t *n,bool v){if(n&&!n->dead){n->focusable=v;if(!v&&n->context->focus==n)n->context->focus=NULL;}}
bool UI_SetText(ui_control_t *n,const char *text)
{
    if(!n||n->dead||!text||(n->kind==UI_LINE_EDIT&&!valid_line_text(text)))return false;
    size_t len=strlen(text);if(len==SIZE_MAX)return false;char *p=malloc(len+1);if(!p)return false;
    memcpy(p,text,len+1);free(n->text);n->text=p;n->caret=len;return true;
}
const char *UI_GetText(const ui_control_t *n){return n&&!n->dead&&n->text?n->text:"";}
static bool checkable(const ui_control_t *n){return n->kind==UI_CHECKBOX||n->kind==UI_BUTTON||n->kind==UI_MENU_ITEM;}
void UI_SetChecked(ui_control_t *n,bool v){if(n&&!n->dead&&checkable(n))n->checked=v;}
bool UI_IsChecked(const ui_control_t *n){return n&&!n->dead&&checkable(n)&&n->checked;}
static bool set_string(char **slot,const char *text)
{
    char *copy=NULL;
    if(text&&*text){size_t len=strlen(text);copy=malloc(len+1);if(!copy)return false;memcpy(copy,text,len+1);}
    free(*slot);*slot=copy;return true;
}
bool UI_SetDetail(ui_control_t *n,const char *text){return n&&!n->dead&&set_string(&n->detail,text);}
const char *UI_GetDetail(const ui_control_t *n){return n&&!n->dead&&n->detail?n->detail:"";}
bool UI_SetTooltip(ui_control_t *n,const char *text){return n&&!n->dead&&set_string(&n->tooltip,text);}
void UI_SetTime(ui_context_t *c,double seconds){if(c&&isfinite(seconds))c->time=seconds;}
void UI_SetAction(ui_control_t *n,ui_action_fn f,void *u){if(n&&!n->dead){n->action=f;n->action_user=u;}}
void UI_SetChanged(ui_control_t *n,ui_action_fn f,void *u){if(n&&!n->dead){n->changed=f;n->changed_user=u;}}
void UI_SetDraw(ui_control_t *n,ui_draw_fn f,void *u){if(n&&!n->dead){n->draw=f;n->draw_user=u;}}
void UI_SetEvent(ui_control_t *n,ui_event_fn f,void *u){if(n&&!n->dead){n->event=f;n->event_user=u;}}
static void apply_theme(ui_control_t *n,const ui_theme_t *t)
{
    if(!n->custom_padding)n->padding=nonnegative(t->padding);
    if(!n->custom_spacing)n->spacing=nonnegative(t->spacing);
    for(ui_control_t *child=n->first;child;child=child->next)apply_theme(child,t);
}
void UI_SetTheme(ui_context_t *c,const ui_theme_t *t){if(c&&t){c->theme=*t;apply_theme(c->root,t);}}
ui_rect_t UI_GetRect(const ui_control_t *n){return n&&!n->dead?n->rect:(ui_rect_t){0,0,0,0};}
ui_control_t *UI_GetFocus(const ui_context_t *c){return c?c->focus:NULL;}
ui_control_t *UI_GetHover(const ui_context_t *c){return c?c->hover:NULL;}
bool UI_WantsText(const ui_context_t *c)
{return c&&c->focus&&c->focus->kind==UI_LINE_EDIT&&effectively_active(c->focus);}

/* A list is rows of text, or a grid of cells when it has a cell size. A
 * row of the grid holds as many cells as fit beside the scroll thumb. */
static bool list_is_grid(const ui_control_t *n){return n->cell_width>0;} /* UI_ListSetGrid keeps both sizes positive, or both zero */
static float list_row_height(const ui_control_t *n)
{ return list_is_grid(n)?n->cell_height:nonnegative(n->context->theme.line_height)+n->padding; }
static int list_columns(const ui_control_t *n)
{
    if(!list_is_grid(n))return 1;
    int columns=(int)floorf((n->rect.width-4)/n->cell_width);
    return columns<1?1:columns;
}
static float list_total_height(const ui_control_t *n)
{
    size_t columns=(size_t)list_columns(n);
    return (float)((n->item_count+columns-1)/columns)*list_row_height(n);
}
static ui_rect_t list_item_rect(const ui_control_t *n,size_t index)
{
    float row=list_row_height(n);size_t columns=(size_t)list_columns(n);
    if(!list_is_grid(n))return (ui_rect_t){n->rect.x,n->rect.y+(float)index*row-n->scroll_y,n->rect.width,row};
    return (ui_rect_t){n->rect.x+(float)(index%columns)*n->cell_width,n->rect.y+(float)(index/columns)*row-n->scroll_y,n->cell_width,row};
}
static int list_index_at(const ui_control_t *n,float x,float y)
{
    float row=list_row_height(n);int columns=list_columns(n);
    if(!(row>0)||x<n->rect.x||y<n->rect.y||x>=n->rect.x+n->rect.width||y>=n->rect.y+n->rect.height)return -1;
    int line=(int)floorf((y-n->rect.y+n->scroll_y)/row),column=list_is_grid(n)?(int)floorf((x-n->rect.x)/n->cell_width):0;
    if(line<0||column<0||column>=columns)return -1;
    long index=(long)line*columns+column;
    return index<(long)n->item_count?(int)index:-1;
}
static void list_clamp_scroll(ui_control_t *n)
{
    n->scroll_max_y=fmaxf(0,list_total_height(n)-n->rect.height);
    n->scroll_y=fminf(fmaxf(0,n->scroll_y),n->scroll_max_y);
}
static void list_reveal(ui_control_t *n,int index)
{
    if(index<0||(size_t)index>=n->item_count)return;
    /* Before the first layout there is no height to scroll within. If a row
     * is taller than the list, its top is what stays in view. */
    if(!(n->rect.height>0))return;
    float row=list_row_height(n),top=(float)(index/list_columns(n))*row;
    if(top+row>n->scroll_y+n->rect.height)n->scroll_y=top+row-n->rect.height;
    if(top<n->scroll_y)n->scroll_y=top;
    list_clamp_scroll(n);
}
static void measure(ui_control_t *n,unsigned depth)
{
    if(depth>=UI_MAX_DEPTH)return;
    const ui_theme_t *t=&n->context->theme;float line=nonnegative(t->line_height);
    float w=0,h=0;size_t count=0;
    for(ui_control_t *x=n->first;x;x=x->next)if(x->visible&&!x->dead){
        measure(x,depth+1);++count;
        if(is_row(n)){w+=x->measured_width;h=fmaxf(h,x->measured_height);}
        else if(n->kind==UI_VBOX||n->kind==UI_MENU){h+=x->measured_height;w=fmaxf(w,x->measured_width);}
    }
    if(is_row(n)||n->kind==UI_VBOX){if(count>1){if(is_row(n))w+=(count-1)*n->spacing;else h+=(count-1)*n->spacing;}w+=2*n->padding;h+=2*n->padding;}
    else if(n->kind==UI_MENU){
        /* The children are the dropdown; the control itself is only its title. */
        n->dropdown_width=w+2*n->padding;n->dropdown_height=h+2*n->padding;w=h=0;
        if(in_menu_bar(n)){w=text_width(n->context,n->text,n->text?strlen(n->text):0)+4*n->padding;h=line+2*n->padding;}
    }
    else if(n->kind==UI_LABEL||n->kind==UI_BUTTON||n->kind==UI_CHECKBOX||n->kind==UI_LINE_EDIT){
        w=text_width(n->context,n->text,n->text?strlen(n->text):0);h=line;
        if(n->kind!=UI_LABEL){w+=2*n->padding;h+=2*n->padding;}
        if(n->kind==UI_CHECKBOX)w+=line+n->spacing;
        /* A field is not made wider by what is typed in it: a row of fields would grow past its parent. What does not
         * fit is moved along so that the caret is in sight. A field given a minimum width is measured at that, so a row of
         * them can share a narrow parent. */
        if(n->kind==UI_LINE_EDIT)w=n->min_width>0?0:96;
    }
    else if(n->kind==UI_MENU_ITEM){
        /* A column for the check mark, the label, then the detail text. */
        w=line+n->spacing+text_width(n->context,n->text,n->text?strlen(n->text):0)+2*n->padding;h=line+2*n->padding;
        if(n->detail)w+=4*n->spacing+text_width(n->context,n->detail,strlen(n->detail));
    }
    else if(n->kind==UI_SEPARATOR)h=2*n->spacing+1;
    else if(n->kind==UI_LIST){w=list_is_grid(n)?n->cell_width+4:96;h=list_is_grid(n)?n->cell_height:3*list_row_height(n);} /* three rows, or one cell */
    n->measured_width=fmaxf(n->min_width,w);n->measured_height=fmaxf(n->min_height,h);
}
static void arrange(ui_control_t *n,ui_rect_t rect,ui_rect_t clip,unsigned depth)
{
    if(depth>=UI_MAX_DEPTH)return;
    n->rect=rect;n->clip=clip;
    ui_rect_t child_clip=(n->clip_children||n->kind==UI_SCROLL)?intersection(clip,rect):clip;
    if(n->kind==UI_MENU){
        if(n->open){
            /* Below the title, or at the point given; kept on screen. Items
             * are clipped to the root only, so the dropdown overlays anything. */
            ui_rect_t root=n->context->root->rect;
            float w=fmaxf(n->dropdown_width,in_menu_bar(n)?rect.width:0),h=n->dropdown_height;
            float x=n->menu_at?n->menu_x:rect.x,y=n->menu_at?n->menu_y:rect.y+rect.height;
            if(x+w>root.x+root.width)x=fmaxf(root.x,root.x+root.width-w);
            if(y+h>root.y+root.height){float above=(n->menu_at?y:rect.y)-h;y=above>=root.y?above:fmaxf(root.y,root.y+root.height-h);}
            n->dropdown=(ui_rect_t){x,y,w,h};float cursor=y+n->padding;
            for(ui_control_t *c=n->first;c;c=c->next)if(c->visible&&!c->dead){
                ui_rect_t cr={x+n->padding,cursor,fmaxf(0,w-2*n->padding),c->measured_height};
                arrange(c,cr,root,depth+1);cursor+=c->measured_height;
            }
        }
        return;
    }
    if(n->kind==UI_LIST){list_clamp_scroll(n);return;}
    if(is_row(n)||n->kind==UI_VBOX){
        bool horizontal=is_row(n);float inner_w=fmaxf(0,rect.width-2*n->padding),inner_h=fmaxf(0,rect.height-2*n->padding);
        float available=horizontal?inner_w:inner_h,total=0;size_t count=0,expanding=0;
        for(ui_control_t *c=n->first;c;c=c->next)if(c->visible&&!c->dead){++count;total+=horizontal?c->measured_width:c->measured_height;if(horizontal?c->expand_x:c->expand_y)++expanding;}
        if(count>1)total+=(count-1)*n->spacing;
        float extra=expanding?fmaxf(0,available-total)/(float)expanding:0,position=0;
        for(ui_control_t *c=n->first;c;c=c->next)if(c->visible&&!c->dead){
            float size=(horizontal?c->measured_width:c->measured_height)+((horizontal?c->expand_x:c->expand_y)?extra:0);
            ui_rect_t cr={rect.x+n->padding,rect.y+n->padding,inner_w,inner_h};
            if(horizontal){cr.x+=position;cr.width=size;cr.height=fmaxf(inner_h,c->measured_height);}
            else {cr.y+=position;cr.height=size;cr.width=fmaxf(inner_w,c->measured_width);}
            arrange(c,cr,child_clip,depth+1);position+=size+n->spacing;
        }
    }else{
        ui_rect_t inner={rect.x+n->padding,rect.y+n->padding,fmaxf(0,rect.width-2*n->padding),fmaxf(0,rect.height-2*n->padding)};
        if(n->kind==UI_ROOT)inner=rect;
        if(n->kind==UI_SCROLL){
            float extent_x=inner.width,extent_y=inner.height;
            for(ui_control_t *c=n->first;c;c=c->next)if(c->visible&&!c->dead){
                float l=inner.width*c->anchors.left+c->offsets.left;
                float t=inner.height*c->anchors.top+c->offsets.top;
                float r=inner.width*c->anchors.right+c->offsets.right;
                float b=inner.height*c->anchors.bottom+c->offsets.bottom;
                extent_x=fmaxf(extent_x,l+fmaxf(c->measured_width,r-l));
                extent_y=fmaxf(extent_y,t+fmaxf(c->measured_height,b-t));
            }
            n->scroll_max_x=fmaxf(0,extent_x-inner.width);n->scroll_max_y=fmaxf(0,extent_y-inner.height);
            n->scroll_x=fminf(n->scroll_x,n->scroll_max_x);n->scroll_y=fminf(n->scroll_y,n->scroll_max_y);
        }
        for(ui_control_t *c=n->first;c;c=c->next)if(c->visible&&!c->dead){
            float l=inner.x+inner.width*c->anchors.left+c->offsets.left;
            float t=inner.y+inner.height*c->anchors.top+c->offsets.top;
            float r=inner.x+inner.width*c->anchors.right+c->offsets.right;
            float b=inner.y+inner.height*c->anchors.bottom+c->offsets.bottom;
            ui_rect_t cr={l,t,fmaxf(c->measured_width,r-l),fmaxf(c->measured_height,b-t)};
            if(n->kind==UI_SCROLL){cr.x-=n->scroll_x;cr.y-=n->scroll_y;}
            arrange(c,cr,child_clip,depth+1);
        }
    }
}
void UI_Layout(ui_context_t *c,float width,float height)
{
    if(!c||c->destroy_requested)return;
    measure(c->root,0);ui_rect_t r={0,0,nonnegative(width),nonnegative(height)};arrange(c->root,r,r,0);
}
static void paint_rect(ui_context_t *c,ui_rect_t r,ui_rect_t clip,ui_color_t color)
{if(!c->destroy_requested&&c->renderer.rect&&intersection(r,clip).width>0&&intersection(r,clip).height>0)c->renderer.rect(c->renderer_user,r,clip,color);}
static bool is_modal(const ui_context_t *c,const ui_control_t *n)
{for(unsigned i=0;i<c->modal_count;++i)if(c->modals[i]==n)return true;return false;}
static void paint_outline(ui_context_t *c,ui_rect_t r,ui_rect_t clip,ui_color_t color)
{
    ui_rect_t edge={r.x,r.y,r.width,1};paint_rect(c,edge,clip,color);edge.y=r.y+r.height-1;paint_rect(c,edge,clip,color);
    edge=(ui_rect_t){r.x,r.y,1,r.height};paint_rect(c,edge,clip,color);edge.x=r.x+r.width-1;paint_rect(c,edge,clip,color);
}
static void paint_text(ui_context_t *c,float x,float y,const char *text,ui_rect_t clip,ui_color_t color)
{if(!c->destroy_requested&&c->renderer.text&&text&&*text&&clip.width>0&&clip.height>0)c->renderer.text(c->renderer_user,x,y,text,clip,color);}
static void draw_list(ui_context_t *c,ui_control_t *n)
{
    ui_theme_t *t=&c->theme;ui_rect_t r=n->rect,clip=intersection(n->clip,r);
    float row=list_row_height(n),line=nonnegative(t->line_height);bool grid=list_is_grid(n);
    paint_rect(c,r,n->clip,t->button);
    if(row>0&&clip.height>0){
        int hover=c->hover==n&&!has_capture(c)?list_index_at(n,c->mouse_x,c->mouse_y):-1;
        size_t first=(size_t)floorf(n->scroll_y/row)*(size_t)list_columns(n);
        for(size_t i=first;i<n->item_count&&!c->destroy_requested;++i){
            ui_rect_t item=list_item_rect(n,i);
            if(item.y>=r.y+r.height)break;
            if((int)i==n->selected)paint_rect(c,item,clip,t->selection);
            else if((int)i==hover)paint_rect(c,item,clip,t->button_hover);
            if(grid){
                /* The picture fills the cell above the line of text, which
                 * is centred if it fits and cut short at the cell if not. */
                float pad=n->padding,side=fminf(item.width-2*pad,item.height-line-3*pad);
                ui_rect_t picture={item.x+(item.width-side)*0.5f,item.y+pad,side,side},cell=intersection(clip,item);
                if(side>0&&n->item_images[i]&&c->renderer.image&&cell.width>0&&cell.height>0)
                    c->renderer.image(c->renderer_user,n->item_images[i],picture,cell);
                float wide=text_width(c,n->items[i],strlen(n->items[i]));
                ui_rect_t label=intersection(clip,(ui_rect_t){item.x+pad,item.y,item.width-2*pad,item.height});
                paint_text(c,wide<item.width-2*pad?item.x+(item.width-wide)*0.5f:item.x+pad,item.y+item.height-line-pad,n->items[i],label,t->text);
                continue;
            }
            paint_text(c,item.x+n->padding,item.y+(row-line)*0.5f,n->items[i],clip,t->text);
            /* Detail text ends short of the scroll thumb. */
            if(n->item_details[i])paint_text(c,item.x+item.width-n->padding-4-text_width(c,n->item_details[i],strlen(n->item_details[i])),item.y+(row-line)*0.5f,n->item_details[i],clip,t->text_dim);
        }
        /* A thumb showing which part of the list is in view. */
        if(n->scroll_max_y>0&&!c->destroy_requested){
            float total=list_total_height(n),size=fmaxf(8,r.height*r.height/total);
            ui_rect_t thumb={r.x+r.width-3,r.y+(r.height-size)*n->scroll_y/n->scroll_max_y,3,size};
            paint_rect(c,thumb,clip,t->outline);
        }
    }
    if(c->focus==n&&!c->destroy_requested)paint_outline(c,r,n->clip,t->focus);
}
/* How far a field's text is moved to the left: none unless it has the focus and its caret is past the field's end. */
static float edit_shift(const ui_context_t *c,const ui_control_t *n,ui_rect_t r)
{
    if(n->kind!=UI_LINE_EDIT||c->focus!=n||!n->text)return 0;
    const float room=r.width-2*n->padding-2,at=text_width(c,n->text,n->caret);
    return at>room?at-room:0;
}
static void draw_control(ui_context_t *c,ui_control_t *n,unsigned depth,bool modal_root)
{
    if(depth>=UI_MAX_DEPTH||c->destroy_requested||!effectively_visible(n)||(!modal_root&&is_modal(c,n)))return;
    ui_theme_t *t=&c->theme;ui_rect_t r=n->rect,clip=n->clip;float line=nonnegative(t->line_height);
    if(n->kind==UI_PANEL||n->kind==UI_POPUP||n->kind==UI_SCROLL||n->kind==UI_MENU_BAR)paint_rect(c,r,clip,t->panel);
    else if(n->kind==UI_BUTTON||n->kind==UI_CHECKBOX||n->kind==UI_LINE_EDIT){
        ui_color_t col=!n->enabled?t->button_disabled:n->pressed?t->button_pressed:n->kind==UI_BUTTON&&n->checked?t->button_checked:c->hover==n?t->button_hover:t->button;
        paint_rect(c,r,clip,col);
        if(c->focus==n&&!c->destroy_requested)paint_outline(c,r,clip,t->focus);
        if(n->kind==UI_CHECKBOX){float size=fminf(line,fmaxf(0,r.height-2*n->padding));ui_rect_t box={r.x+n->padding,r.y+(r.height-size)*0.5f,size,size};paint_rect(c,box,clip,n->checked?t->check:t->panel);}
    }
    else if(n->kind==UI_LIST)draw_list(c,n);
    else if(n->kind==UI_SEPARATOR){ui_rect_t rule={r.x,r.y+floorf(r.height*0.5f),r.width,1};paint_rect(c,rule,clip,t->outline);}
    else if(n->kind==UI_MENU_ITEM){
        /* One highlight: the focused item, which the pointer also sets. */
        if(n->enabled&&c->focus==n)paint_rect(c,r,clip,t->button_hover);
        ui_color_t ink=n->enabled?t->text:t->text_dim;ui_rect_t inner=intersection(clip,r);
        if(n->checked){float size=floorf(line*0.5f);ui_rect_t mark={r.x+n->padding+(line-size)*0.5f,r.y+(r.height-size)*0.5f,size,size};paint_rect(c,mark,inner,n->enabled?t->check:t->text_dim);}
        paint_text(c,r.x+n->padding+line+n->spacing,r.y+(r.height-line)*0.5f,n->text,inner,ink);
        if(n->detail)paint_text(c,r.x+r.width-n->padding-text_width(c,n->detail,strlen(n->detail)),r.y+(r.height-line)*0.5f,n->detail,inner,t->text_dim);
    }
    else if(n->kind==UI_MENU){
        if(in_menu_bar(n)){
            if(n->open)paint_rect(c,r,clip,t->button_pressed);
            else if(c->hover==n&&n->enabled)paint_rect(c,r,clip,t->button_hover);
            paint_text(c,r.x+2*n->padding,r.y+(r.height-line)*0.5f,n->text,intersection(clip,r),n->enabled?t->text:t->text_dim);
        }
        if(n->open){ui_rect_t root=c->root->rect;paint_rect(c,n->dropdown,root,t->panel);paint_outline(c,n->dropdown,root,t->outline);}
    }
    if(!c->destroy_requested&&effectively_visible(n)&&(n->kind==UI_LABEL||n->kind==UI_BUTTON||n->kind==UI_CHECKBOX||n->kind==UI_LINE_EDIT)&&c->renderer.text&&n->text&&*n->text){
        float x=r.x+(n->kind==UI_LABEL?0:n->padding),y=r.y+(r.height-line)*0.5f;
        if(n->kind==UI_CHECKBOX)x+=line+n->spacing;
        /* A button's caption is centred when there is room to spare. */
        if(n->kind==UI_BUTTON)x=fmaxf(x,r.x+floorf((r.width-text_width(c,n->text,strlen(n->text)))*0.5f));
        x-=edit_shift(c,n,r);
        c->renderer.text(c->renderer_user,x,y,n->text,intersection(clip,r),t->text);
    }
    if(!c->destroy_requested&&effectively_visible(n)&&n->kind==UI_LINE_EDIT&&c->focus==n&&n->enabled){
        ui_rect_t caret={r.x+n->padding+text_width(c,n->text,n->caret)-edit_shift(c,n,r),r.y+n->padding,1,fmaxf(0,r.height-2*n->padding)};
        paint_rect(c,caret,intersection(clip,r),t->focus);
    }
    if(!c->destroy_requested&&effectively_visible(n)&&n->draw)
        n->draw(n,r,intersection(clip,r),n->draw_user);
    if(n->kind==UI_MENU&&!n->open)return;
    for(ui_control_t *x=n->first,*next;x&&!c->destroy_requested&&effectively_visible(n);x=next){next=x->next;draw_control(c,x,depth+1,false);}
}
/* The nearest control at or above the hover target that has a tooltip, once
 * the pointer has rested there and while no button is held. */
static ui_control_t *tooltip_owner(const ui_context_t *c)
{
    if(!c->hover||c->tooltip_suppressed||has_capture(c)||c->time-c->hover_since<UI_TOOLTIP_DELAY)return NULL;
    for(ui_control_t *n=c->hover;n;n=n->parent)if(n->tooltip&&effectively_active(n))return n;
    return NULL;
}
ui_control_t *UI_GetTooltip(const ui_context_t *c){return c&&!c->destroy_requested?tooltip_owner(c):NULL;}
void UI_Draw(ui_context_t *c)
{
    if(!c||c->destroy_requested)return;
    begin(c);draw_control(c,c->root,0,false);
    for(unsigned i=0;i<c->modal_count&&!c->destroy_requested;++i){
        /* Shade what a dialog covers; a menu leaves the rest readable. */
        if(c->modals[i]->kind==UI_POPUP&&c->theme.dim.a>0)paint_rect(c,c->root->rect,c->root->rect,c->theme.dim);
        draw_control(c,c->modals[i],0,true);
    }
    ui_control_t *tip=c->destroy_requested?NULL:tooltip_owner(c);
    if(tip){
        ui_theme_t *t=&c->theme;ui_rect_t root=c->root->rect;float pad=nonnegative(t->padding);
        ui_rect_t box={c->mouse_x+12,c->mouse_y+18,text_width(c,tip->tooltip,strlen(tip->tooltip))+2*pad,nonnegative(t->line_height)+2*pad};
        /* Keep it on screen; above the pointer when there is no room below. */
        if(box.x+box.width>root.x+root.width)box.x=fmaxf(root.x,root.x+root.width-box.width);
        if(box.y+box.height>root.y+root.height)box.y=fmaxf(root.y,c->mouse_y-box.height-6);
        paint_rect(c,box,root,t->tooltip);paint_outline(c,box,root,t->outline);
        paint_text(c,box.x+pad,box.y+pad,tip->tooltip,intersection(root,box),t->text);
    }
    end(c);
}
static ui_control_t *hit(ui_control_t *n,float x,float y,unsigned depth)
{
    if(depth>=UI_MAX_DEPTH||n->dead||!n->visible||!n->enabled)return NULL;
    if(n->kind==UI_MENU){
        /* An open dropdown is not confined to the clip of the menu's title. */
        if(n->open){
            for(ui_control_t *q=n->last;q;q=q->prev){ui_control_t *found=hit(q,x,y,depth+1);if(found)return found;}
            if(contains(n->dropdown,x,y))return n;
        }
        return contains(n->clip,x,y)&&contains(n->rect,x,y)?n:NULL;
    }
    if(!contains(n->clip,x,y))return NULL;
    for(ui_control_t *q=n->last;q;q=q->prev){ui_control_t *found=hit(q,x,y,depth+1);if(found)return found;}
    return n->mouse_filter!=UI_MOUSE_IGNORE&&contains(n->rect,x,y)?n:NULL;
}
ui_control_t *UI_GetModal(const ui_context_t *c)
{return c&&c->modal_count?c->modals[c->modal_count-1]:NULL;}
bool UI_CanCancel(const ui_context_t *c)
{
    if(!c||c->destroy_requested)return false;
    if(c->modal_count||c->popup_escape_capture)return true;
    for(const ui_control_t *n=c->focus;n;n=n->parent)
        if(n->kind==UI_POPUP&&effectively_active(n))return true;
    return false;
}
bool UI_Scroll(ui_context_t *c,float x,float y,float dx,float dy)
{
    if(!c||c->destroy_requested||!isfinite(x)||!isfinite(y)||!isfinite(dx)||!isfinite(dy))return false;
    begin(c);ui_control_t *base=UI_GetModal(c);ui_control_t *target=hit(base?base:c->root,x,y,0);
    bool consumed=base!=NULL;
    for(ui_control_t *n=target;n;n=n->parent){
        if(n->kind==UI_SCROLL){
            consumed=true;float old_x=n->scroll_x,old_y=n->scroll_y;
            UI_SetScroll(n,n->scroll_x+dx,n->scroll_y+dy);
            if(n->scroll_x!=old_x||n->scroll_y!=old_y)break;
        }
        if(n->kind==UI_LIST){
            consumed=true;float old_y=n->scroll_y;
            n->scroll_y+=dy;list_clamp_scroll(n);
            if(n->scroll_y!=old_y)break;
        }
        if(n==base)break;
    }
    end(c);return consumed;
}
static bool send(ui_control_t *n,const ui_event_t *e)
{
    bool handled=false;
    while(n&&!n->dead&&!n->context->destroy_requested){ui_control_t *parent=n->parent;ui_mouse_filter_t filter=n->mouse_filter;
        if(filter!=UI_MOUSE_IGNORE&&n->event&&n->event(n,e,n->event_user))handled=true;
        if(handled||filter==UI_MOUSE_STOP)break;
        n=parent;
    }
    return handled;
}
static void focus_inner(ui_context_t *c,ui_control_t *n)
{
    if(n&&(!n->focusable||n->context!=c||!effectively_active(n)))n=NULL;
    if(n&&c->modal_count&&!subtree(n,c->modals[c->modal_count-1]))return;
    if(c->focus==n)return;
    ui_control_t *old=c->focus;c->focus=NULL;
    if(old&&!old->dead&&old->event){ui_event_t e={.type=UI_EVENT_FOCUS_OUT};old->event(old,&e,old->event_user);}
    if(!c->destroy_requested&&n&&!n->dead&&effectively_active(n)){c->focus=n;if(n->event){ui_event_t e={.type=UI_EVENT_FOCUS_IN};n->event(n,&e,n->event_user);}}
}
void UI_Focus(ui_context_t *c,ui_control_t *n){if(!c||c->destroy_requested)return;begin(c);focus_inner(c,n);end(c);}
static void close_overlay(ui_control_t *n);
static bool open_menu(ui_control_t *n,bool at,float x,float y);
static ui_control_t *top_menu(const ui_context_t *c)
{ return c->modal_count&&c->modals[c->modal_count-1]->kind==UI_MENU?c->modals[c->modal_count-1]:NULL; }
/* While a menu from a menu bar is open, the other titles in that bar stay
 * live even though the open menu is modal. */
static ui_control_t *menu_sibling_at(const ui_context_t *c,float x,float y)
{
    ui_control_t *menu=top_menu(c);
    if(!menu||!in_menu_bar(menu))return NULL;
    for(ui_control_t *s=menu->parent->first;s;s=s->next)
        if(s!=menu&&s->kind==UI_MENU&&effectively_active(s)&&contains(s->rect,x,y)&&contains(s->clip,x,y))return s;
    return NULL;
}
/* Activating an item closes its menu first, so the action is free to open a
 * dialog or another menu. */
static void activate_menu_item(ui_control_t *item)
{
    ui_action_fn action=item->action;void *user=item->action_user;
    if(item->parent&&item->parent->kind==UI_MENU)close_overlay(item->parent);
    if(action&&!item->dead&&!item->context->destroy_requested)action(item,user);
}
static void list_select(ui_control_t *n,int index,bool notify)
{
    if(index<-1||index>=(int)n->item_count)return;
    bool changed=n->selected!=index;n->selected=index;list_reveal(n,index);
    if(changed&&notify&&n->changed)n->changed(n,n->changed_user);
}
bool UI_MouseMove(ui_context_t *c,float x,float y)
{
    if(!c||c->destroy_requested||!isfinite(x)||!isfinite(y))return false;
    /* Only a pointer that actually moved switches menus: a menu opened from
     * the keyboard must not jump to whichever title the pointer rests on. */
    begin(c);bool moved=x!=c->mouse_x||y!=c->mouse_y;c->mouse_x=x;c->mouse_y=y;
    ui_control_t *other=has_capture(c)||!moved?NULL:menu_sibling_at(c,x,y);
    if(other){close_overlay(top_menu(c));open_menu(other,false,0,0);}
    ui_control_t *base=c->modal_count?c->modals[c->modal_count-1]:c->root;
    ui_control_t *target=hit(base,x,y,0),*old=c->hover;
    if(old!=target){c->hover=target;c->hover_since=c->time;c->tooltip_suppressed=false;
        if(target&&target->kind==UI_MENU_ITEM)focus_inner(c,target);
        if(old&&!old->dead&&old->event){ui_event_t e={.type=UI_EVENT_MOUSE_EXIT,.x=x,.y=y};old->event(old,&e,old->event_user);}
        if(!c->destroy_requested&&target&&effectively_active(target)&&target->event){ui_event_t e={.type=UI_EVENT_MOUSE_ENTER,.x=x,.y=y};target->event(target,&e,target->event_user);}}
    bool captured=has_capture(c);ui_event_t e={.type=UI_EVENT_MOUSE_MOVE,.x=x,.y=y};
    if(captured){
        ui_control_t *seen[UI_POINTER_BUTTONS];int count=0;
        for(int i=0;i<UI_POINTER_BUTTONS&&!c->destroy_requested;++i){ui_control_t *receiver=c->capture[i];bool duplicate=false;
            for(int j=0;j<count;++j)if(seen[j]==receiver)duplicate=true;
            if(receiver&&!duplicate&&effectively_active(receiver)){seen[count++]=receiver;send(receiver,&e);}}
    }else if(!c->destroy_requested&&c->hover&&effectively_active(c->hover))send(c->hover,&e);
    bool consumed=captured||c->hover||c->modal_count;end(c);return consumed;
}
bool UI_MouseButton(ui_context_t *c,int button,bool down,float x,float y)
{
    if(!c||c->destroy_requested||!isfinite(x)||!isfinite(y))return false;
    begin(c);
    int slot=button>=1&&button<=UI_POINTER_BUTTONS?button-1:-1;
    if(slot>=0&&!down&&c->cancelled_capture[slot]){c->cancelled_capture[slot]=false;end(c);return true;}
    if(slot>=0&&!down&&c->modal_outside_capture[slot]){c->modal_outside_capture[slot]=false;end(c);return true;}
    if(slot>=0&&down&&c->capture[slot]){end(c);return true;}
    if(slot>=0&&down){c->modal_outside_capture[slot]=false;c->cancelled_capture[slot]=false;}
    if(down)c->tooltip_suppressed=true;
    if(down&&button==1){
        /* A press on another title of the open menu's bar switches menus. */
        ui_control_t *other=menu_sibling_at(c,x,y);
        if(other){close_overlay(top_menu(c));open_menu(other,false,0,0);if(slot>=0)c->modal_outside_capture[slot]=true;end(c);return true;}
    }
    if(down&&button==1&&!c->modal_count){
        for(ui_control_t *p=c->focus;p;p=p->parent)
            if(p->kind==UI_POPUP){
                if(p->popup_close_outside&&(!contains(p->rect,x,y)||!contains(p->clip,x,y)))UI_ClosePopup(p);
                break;
            }
    }
    ui_control_t *base=c->modal_count?c->modals[c->modal_count-1]:c->root;
    ui_control_t *target=down?hit(base,x,y,0):((slot>=0&&c->capture[slot])?c->capture[slot]:hit(base,x,y,0));
    if(!target&&c->modal_count){
        if(down&&slot>=0)c->modal_outside_capture[slot]=true;
        if(down&&button==1&&base->popup_close_outside)close_overlay(base);
        end(c);return true;
    }
    if(!target){if(down&&button==1)focus_inner(c,NULL);end(c);return false;}
    if(down&&button==1&&target->kind==UI_MENU&&contains(target->rect,x,y)&&contains(target->clip,x,y)){
        /* A title opens its dropdown on the press and closes it on the next.
         * The matching release is swallowed. */
        if(target->open)close_overlay(target);else open_menu(target,false,0,0);
        if(slot>=0)c->modal_outside_capture[slot]=true;
        end(c);return true;
    }
    if(down&&slot>=0)c->capture[slot]=target;
    if(down&&button==1){target->pressed=true;focus_inner(c,target->focusable?target:NULL);
        if(!target->dead&&target->kind==UI_LINE_EDIT){
            target->caret=text_boundary_at(c,target->text,x-target->rect.x-target->padding+edit_shift(c,target,target->rect));
        }
        if(!target->dead&&target->kind==UI_LIST){
            int index=list_index_at(target,x,y);
            if(index>=0){
                bool again=index==target->last_click_item&&c->time-target->last_click_time<=UI_DOUBLE_CLICK;
                target->last_click_item=again?-1:index;target->last_click_time=c->time;
                list_select(target,index,true);
                if(again&&!target->dead&&!c->destroy_requested&&target->action)target->action(target,target->action_user);
            }
        }}
    ui_event_t e={.type=down?UI_EVENT_MOUSE_DOWN:UI_EVENT_MOUSE_UP,.x=x,.y=y,.button=button};send(target,&e);
    if(!down&&button==1){
        bool activate=!c->destroy_requested&&c->capture[0]==target&&!target->dead&&target->pressed&&effectively_active(target)&&contains(target->rect,x,y)&&contains(target->clip,x,y);
        c->capture[0]=NULL;target->pressed=false;
        if(activate&&(target->kind==UI_BUTTON||target->kind==UI_CHECKBOX)){
            if(target->kind==UI_CHECKBOX)target->checked=!target->checked;
            if(target->action)target->action(target,target->action_user);
        }
        else if(activate&&target->kind==UI_MENU_ITEM)activate_menu_item(target);
    }
    else if(!down&&slot>=0)c->capture[slot]=NULL;
    end(c);return true;
}
static void focus_collect(ui_control_t *n,ui_control_t **first,ui_control_t **last,ui_control_t *current,ui_control_t **previous,ui_control_t **next,unsigned depth)
{
    if(depth>=UI_MAX_DEPTH||n->dead||!n->visible||!n->enabled)return;
    if(n->focusable){if(!*first)*first=n;if(*last==current&&!*next)*next=n;if(n==current)*previous=*last;*last=n;}
    if(n->kind==UI_MENU&&!n->open)return;
    for(ui_control_t *x=n->first;x;x=x->next)focus_collect(x,first,last,current,previous,next,depth+1);
}
void UI_SetPopupCloseOnOutside(ui_control_t *n,bool enabled)
{if(n&&!n->dead&&n->kind==UI_POPUP)n->popup_close_outside=enabled;}
bool UI_OpenPopup(ui_control_t *n,bool modal)
{
    if(!n||n->dead||n->context->destroy_requested||n->kind!=UI_POPUP||!n->parent||!n->enabled)return false;
    ui_context_t *c=n->context;
    for(unsigned i=0;i<c->modal_count;++i)if(c->modals[i]==n)return modal&&i+1==c->modal_count;
    if(modal&&c->modal_count==UI_MAX_MODALS)return false;
    if(!modal&&c->modal_count&&!subtree(n,c->modals[c->modal_count-1]))return false;
    begin(c);bool old_visible=n->visible;n->visible=true;
    if(!effectively_active(n)){n->visible=old_visible;end(c);return false;}
    ui_control_t *prior=c->focus;
    if(modal){clear_captures(c,NULL);c->hover=NULL;c->modals[c->modal_count]=n;c->restore_focus[c->modal_count]=prior;++c->modal_count;}
    UI_Layout(c,c->root->rect.width,c->root->rect.height);
    ui_control_t *first=NULL,*last=NULL,*previous=NULL,*next=NULL;
    focus_collect(n,&first,&last,NULL,&previous,&next,0);
    if(modal||first)focus_inner(c,first);
    bool result=!c->destroy_requested&&!n->dead&&n->visible;
    end(c);return result;
}
static bool open_menu(ui_control_t *n,bool at,float x,float y)
{
    if(!n||n->dead||n->context->destroy_requested||n->kind!=UI_MENU||!n->parent||!n->enabled)return false;
    ui_context_t *c=n->context;
    if(!n->open&&c->modal_count==UI_MAX_MODALS)return false;
    begin(c);
    if(!effectively_active(n)){end(c);return false;}
    n->menu_at=at;n->menu_x=x;n->menu_y=y;
    if(!n->open){
        ui_control_t *prior=c->focus;
        n->open=true;clear_captures(c,NULL);c->hover=NULL;
        c->modals[c->modal_count]=n;c->restore_focus[c->modal_count]=prior;++c->modal_count;
        /* Nothing is highlighted until the pointer or a key picks an item. */
        focus_inner(c,NULL);
    }
    if(!c->destroy_requested)UI_Layout(c,c->root->rect.width,c->root->rect.height);
    bool result=!c->destroy_requested&&!n->dead&&n->open;
    end(c);return result;
}
bool UI_OpenMenu(ui_control_t *n){return open_menu(n,false,0,0);}
bool UI_OpenMenuAt(ui_control_t *n,float x,float y){return isfinite(x)&&isfinite(y)&&open_menu(n,true,x,y);}
bool UI_IsMenuOpen(const ui_control_t *n){return n&&!n->dead&&n->kind==UI_MENU&&n->open;}
void UI_CloseMenu(ui_control_t *n){if(n&&!n->dead&&!n->context->destroy_requested&&n->kind==UI_MENU&&n->open)close_overlay(n);}
void UI_ClosePopup(ui_control_t *n)
{
    if(!n||n->dead||n->context->destroy_requested||n->kind!=UI_POPUP)return;
    close_overlay(n);
}
static void close_overlay(ui_control_t *n)
{
    if(!n||n->dead||n->context->destroy_requested)return;
    ui_context_t *c=n->context;begin(c);
    unsigned index=0;while(index<c->modal_count&&c->modals[index]!=n)++index;
    if(index<c->modal_count){
        ui_control_t *restore=c->restore_focus[index];
        for(unsigned i=index;i<c->modal_count;++i){ui_control_t *m=c->modals[i];set_overlay_shown(m,false);
            if(subtree(c->hover,m))c->hover=NULL;
            clear_captures(c,m);
            c->modals[i]=c->restore_focus[i]=NULL;
        }
        c->modal_count=index;focus_inner(c,restore);
    }else{
        dismiss_subtree_modals(c,n);set_overlay_shown(n,false);
        if(subtree(c->focus,n))focus_inner(c,NULL);
        if(subtree(c->hover,n))c->hover=NULL;
        clear_captures(c,n);
    }
    end(c);
}
bool UI_Key(ui_context_t *c,ui_key_t key,bool down,bool shift)
{
    if(!c||c->destroy_requested)return false;
    begin(c);
    if(key==UI_KEY_ESCAPE&&c->popup_escape_capture){if(!down)c->popup_escape_capture=false;end(c);return true;}
    if(down&&key==UI_KEY_ESCAPE&&c->modal_count){c->popup_escape_capture=true;close_overlay(c->modals[c->modal_count-1]);end(c);return true;}
    if(down&&key==UI_KEY_ESCAPE&&!c->modal_count){
        for(ui_control_t *n=c->focus;n;n=n->parent)if(n->kind==UI_POPUP){c->popup_escape_capture=true;UI_ClosePopup(n);end(c);return true;}
    }
    ui_control_t *menu=top_menu(c);
    if(down&&menu&&(key==UI_KEY_UP||key==UI_KEY_DOWN)){
        /* Step through the items, wrapping; the first press picks an end. */
        ui_control_t *first=NULL,*last=NULL,*prev=NULL,*next=NULL;
        focus_collect(menu,&first,&last,subtree(c->focus,menu)?c->focus:NULL,&prev,&next,0);
        if(first)focus_inner(c,key==UI_KEY_UP?(prev?prev:last):(next?next:first));
        end(c);return true;
    }
    if(down&&menu&&(key==UI_KEY_LEFT||key==UI_KEY_RIGHT)&&in_menu_bar(menu)){
        ui_control_t *other=menu;
        do{
            other=key==UI_KEY_RIGHT?(other->next?other->next:menu->parent->first):(other->prev?other->prev:menu->parent->last);
        }while(other!=menu&&(other->kind!=UI_MENU||!effectively_active(other)));
        if(other!=menu){
            close_overlay(menu);
            if(open_menu(other,false,0,0)){
                ui_control_t *first=NULL,*last=NULL,*prev=NULL,*next=NULL;
                focus_collect(other,&first,&last,NULL,&prev,&next,0);focus_inner(c,first);
            }
        }
        end(c);return true;
    }
    if(down&&key==UI_KEY_TAB){ui_control_t *first=NULL,*last=NULL,*prev=NULL,*next=NULL;
        focus_collect(c->modal_count?c->modals[c->modal_count-1]:c->root,&first,&last,c->focus,&prev,&next,0);
        if(first){focus_inner(c,shift?(prev?prev:last):(next?next:first));end(c);return true;}}
    ui_control_t *n=c->focus;if(!n||n->dead||!effectively_active(n)){bool consumed=c->modal_count!=0;end(c);return consumed;}
    ui_event_t e={.type=down?UI_EVENT_KEY_DOWN:UI_EVENT_KEY_UP,.key=key,.shift=shift};bool handled=send(n,&e);
    if(down&&!handled&&!c->destroy_requested&&effectively_active(n)&&n->kind==UI_LINE_EDIT){
        size_t len=strlen(n->text),at=n->caret,next=at;
        if(key==UI_KEY_LEFT&&at){--n->caret;while(n->caret&&((unsigned char)n->text[n->caret]&0xc0)==0x80)--n->caret;}
        else if(key==UI_KEY_RIGHT&&at<len){++n->caret;while(n->caret<len&&((unsigned char)n->text[n->caret]&0xc0)==0x80)++n->caret;}
        else if(key==UI_KEY_HOME)n->caret=0;
        else if(key==UI_KEY_END)n->caret=len;
        else if((key==UI_KEY_BACKSPACE&&at)||(key==UI_KEY_DELETE&&at<len)){
            if(key==UI_KEY_BACKSPACE){--at;while(at&&((unsigned char)n->text[at]&0xc0)==0x80)--at;}
            else {++next;while(next<len&&((unsigned char)n->text[next]&0xc0)==0x80)++next;}
            memmove(n->text+at,n->text+next,len-next+1);n->caret=at;
            if(n->changed)n->changed(n,n->changed_user);
        }else if(key==UI_KEY_ENTER&&n->action)n->action(n,n->action_user);
    }
    else if(down&&!handled&&!c->destroy_requested&&effectively_active(n)&&(key==UI_KEY_ENTER||key==UI_KEY_SPACE)&&(n->kind==UI_BUTTON||n->kind==UI_CHECKBOX)){
        if(n->kind==UI_CHECKBOX)n->checked=!n->checked;
        if(n->action)n->action(n,n->action_user);
    }
    else if(down&&!handled&&!c->destroy_requested&&effectively_active(n)&&(key==UI_KEY_ENTER||key==UI_KEY_SPACE)&&n->kind==UI_MENU_ITEM)
        activate_menu_item(n);
    else if(down&&!handled&&!c->destroy_requested&&effectively_active(n)&&n->kind==UI_LIST){
        int count=(int)n->item_count,columns=list_columns(n),at=n->selected;
        int page=(int)fmaxf(1,floorf(n->rect.height/fmaxf(1,list_row_height(n)))-1)*columns;
        if(key==UI_KEY_ENTER){if(at>=0&&n->action)n->action(n,n->action_user);}
        else if(count){
            int to=at;
            /* In a grid Up and Down keep the column; Left and Right step
             * through the items, which rows have no use for. */
            if(key==UI_KEY_UP)to=at<0?count-1:at>=columns?at-columns:at;
            else if(key==UI_KEY_DOWN)to=at<0?0:at+columns<count?at+columns:columns>1?at:count-1;
            else if(key==UI_KEY_LEFT&&columns>1)to=at<0?count-1:at-1;
            else if(key==UI_KEY_RIGHT&&columns>1)to=at+1;
            else if(key==UI_KEY_PAGE_UP)to=at<0?0:at-page;
            else if(key==UI_KEY_PAGE_DOWN)to=at+page;
            else if(key==UI_KEY_HOME)to=0;
            else if(key==UI_KEY_END)to=count-1;
            to=to<0?0:to>=count?count-1:to;
            list_select(n,to,true);
        }
    }
    end(c);return true;
}
bool UI_TextInput(ui_context_t *c,const char *text)
{
    if(!c||c->destroy_requested||!text||!*text||!valid_line_text(text))return false;
    begin(c);ui_control_t *n=c->focus;
    if(!n||n->dead||n->kind!=UI_LINE_EDIT||!effectively_active(n)){end(c);return false;}
    size_t len=strlen(n->text),add=strlen(text);
    if(add>4096-len){end(c);return false;}
    /* Input may alias the line's current text; preserve it across realloc and
     * overlapping insertions. */
    char *insert=malloc(add);if(!insert){end(c);return false;}memcpy(insert,text,add);
    char *next=realloc(n->text,len+add+1);if(!next){free(insert);end(c);return false;}
    n->text=next;memmove(next+n->caret+add,next+n->caret,len-n->caret+1);memcpy(next+n->caret,insert,add);n->caret+=add;free(insert);
    if(n->changed)n->changed(n,n->changed_user);
    end(c);return true;
}

void UI_ListClear(ui_control_t *n)
{
    if(!n||n->dead||n->kind!=UI_LIST)return;
    for(size_t i=0;i<n->item_count;++i){free(n->items[i]);free(n->item_details[i]);}
    n->item_count=0;n->selected=n->last_click_item=-1;n->scroll_y=0;list_clamp_scroll(n);
}
static bool list_add(ui_control_t *n,const char *text,const char *detail,int image)
{
    if(!n||n->dead||n->kind!=UI_LIST||!text||n->item_count>=UI_LIST_MAX_ITEMS)return false;
    if(n->item_count==n->item_capacity){
        /* Each array is grown before the capacity is, so that all three
         * always hold at least the recorded capacity. */
        size_t capacity=n->item_capacity?n->item_capacity*2:16;
        char **items=realloc(n->items,capacity*sizeof(*items));if(!items)return false;
        n->items=items;
        char **details=realloc(n->item_details,capacity*sizeof(*details));if(!details)return false;
        n->item_details=details;
        int *images=realloc(n->item_images,capacity*sizeof(*images));if(!images)return false;
        n->item_images=images;n->item_capacity=capacity;
    }
    char *copy=NULL,*detail_copy=NULL;
    if(!set_string(&detail_copy,detail))return false;
    size_t len=strlen(text);copy=malloc(len+1);if(!copy){free(detail_copy);return false;}
    memcpy(copy,text,len+1);n->items[n->item_count]=copy;n->item_images[n->item_count]=image;n->item_details[n->item_count++]=detail_copy;
    list_clamp_scroll(n);return true;
}
bool UI_ListAddDetail(ui_control_t *n,const char *text,const char *detail){return list_add(n,text,detail,0);}
bool UI_ListAdd(ui_control_t *n,const char *text){return list_add(n,text,NULL,0);}
bool UI_ListAddImage(ui_control_t *n,const char *text,int image){return list_add(n,text,NULL,image);}
int UI_ListImage(const ui_control_t *n,size_t index){return n&&!n->dead&&n->kind==UI_LIST&&index<n->item_count?n->item_images[index]:0;}
void UI_ListSetGrid(ui_control_t *n,float cell_width,float cell_height)
{
    if(!n||n->dead||n->kind!=UI_LIST)return;
    bool grid=isfinite(cell_width)&&isfinite(cell_height)&&cell_width>0&&cell_height>0;
    n->cell_width=grid?cell_width:0;n->cell_height=grid?cell_height:0;
    list_clamp_scroll(n);if(n->selected>=0)list_reveal(n,n->selected);
}
int UI_ListItemAt(const ui_control_t *n,float x,float y){return n&&!n->dead&&n->kind==UI_LIST?list_index_at(n,x,y):-1;}
const char *UI_ListDetail(const ui_control_t *n,size_t index)
{return n&&!n->dead&&n->kind==UI_LIST&&index<n->item_count&&n->item_details[index]?n->item_details[index]:"";}
size_t UI_ListCount(const ui_control_t *n){return n&&!n->dead&&n->kind==UI_LIST?n->item_count:0;}
const char *UI_ListItem(const ui_control_t *n,size_t index)
{return n&&!n->dead&&n->kind==UI_LIST&&index<n->item_count?n->items[index]:NULL;}
int UI_ListSelected(const ui_control_t *n){return n&&!n->dead&&n->kind==UI_LIST?n->selected:-1;}
void UI_ListSelect(ui_control_t *n,int index){if(n&&!n->dead&&n->kind==UI_LIST)list_select(n,index,false);}

bool UI_AddDialog(ui_control_t *parent,const char *title,float width,float height,ui_dialog_t *dialog)
{
    if(!dialog)return false;
    memset(dialog,0,sizeof(*dialog));
    if(!parent||!isfinite(width)||!isfinite(height)||width<=0||height<=0)return false;
    ui_control_t *popup=UI_Add(parent,UI_POPUP,"");if(!popup)return false;
    const ui_theme_t *t=&popup->context->theme;float pad=fmaxf(8,nonnegative(t->padding)*2),line=nonnegative(t->line_height),row=line+2*nonnegative(t->padding);
    UI_SetRect(popup,(ui_edges_t){0.5f,0.5f,0.5f,0.5f},(ui_edges_t){-width*0.5f,-height*0.5f,width*0.5f,height*0.5f});
    UI_SetPadding(popup,0);UI_SetPopupCloseOnOutside(popup,false);
    dialog->popup=popup;
    dialog->title=UI_Add(popup,UI_LABEL,title?title:"");
    dialog->body=UI_Add(popup,UI_VBOX,"");
    dialog->buttons=UI_Add(popup,UI_HBOX,"");
    ui_control_t *spacer=dialog->buttons?UI_Add(dialog->buttons,UI_CUSTOM,""):NULL;
    if(!dialog->title||!dialog->body||!dialog->buttons||!spacer){UI_Remove(popup);memset(dialog,0,sizeof(*dialog));return false;}
    UI_SetRect(dialog->title,(ui_edges_t){0,0,1,0},(ui_edges_t){pad,pad,-pad,pad+line});
    UI_SetRect(dialog->body,(ui_edges_t){0,0,1,1},(ui_edges_t){pad,2*pad+line,-pad,-(2*pad+row)});
    UI_SetRect(dialog->buttons,(ui_edges_t){0,1,1,1},(ui_edges_t){pad,-(pad+row),-pad,-pad});
    UI_SetPadding(dialog->body,0);UI_SetPadding(dialog->buttons,0);
    /* An expanding spacer pushes the buttons to the right. */
    UI_SetExpand(spacer,true,false);
    return true;
}
ui_control_t *UI_AddDialogButton(const ui_dialog_t *dialog,const char *text,ui_action_fn action,void *user)
{
    if(!dialog||!dialog->buttons)return NULL;
    ui_control_t *button=UI_Add(dialog->buttons,UI_BUTTON,text?text:"");
    if(button){UI_SetMinSize(button,72,0);UI_SetAction(button,action,user);}
    return button;
}
