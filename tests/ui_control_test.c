#include "ui_control.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static int rects, texts, clicks, changes, enters, exits, bubbled;
static ui_rect_t last_clip;
static void rect(void *u,ui_rect_t r,ui_rect_t clip,ui_color_t color)
{ (void)u;(void)r;(void)color;++rects;last_clip=clip; }
static void text(void *u,float x,float y,const char *s,ui_rect_t clip,ui_color_t color)
{ (void)u;(void)x;(void)y;(void)s;(void)color;++texts;last_clip=clip; }
static void action(ui_control_t *n,void *u){(void)n;(*(int *)u)++;}
static void remove_self(ui_control_t *n,void *u){(*(int *)u)++;UI_Remove(n);}
static void destroy_context(ui_control_t *n,void *u){(void)n;UI_Destroy((ui_context_t *)u);}
static bool destroy_on_down(ui_control_t *n,const ui_event_t *e,void *u)
{(void)n;if(e->type==UI_EVENT_MOUSE_DOWN)UI_Destroy((ui_context_t *)u);return false;}
typedef struct {ui_context_t *context;int calls;} destroy_renderer_t;
static void destroy_during_draw(void *u,ui_rect_t r,ui_rect_t clip,ui_color_t color)
{(void)r;(void)clip;(void)color;destroy_renderer_t *d=u;++d->calls;UI_Destroy(d->context);}
typedef struct {ui_context_t *context;ui_rect_t rect,clip;int calls;bool remove,destroy;} custom_state_t;
static void custom_draw(ui_control_t *n,ui_rect_t rect,ui_rect_t clip,void *user)
{
    custom_state_t *state=user;state->rect=rect;state->clip=clip;++state->calls;
    if(state->remove)UI_Remove(n);
    if(state->destroy)UI_Destroy(state->context);
}
static bool events(ui_control_t *n,const ui_event_t *e,void *u)
{(void)n;(void)u;if(e->type==UI_EVENT_MOUSE_ENTER)++enters;if(e->type==UI_EVENT_MOUSE_EXIT)++exits;if(e->type==UI_EVENT_MOUSE_DOWN)++bubbled;return false;}
typedef struct {int downs[9],ups[9],moves;} pointer_counts_t;
static bool pointer_events(ui_control_t *n,const ui_event_t *e,void *u)
{
    (void)n;pointer_counts_t *counts=u;
    if(e->button>=1&&e->button<=8){if(e->type==UI_EVENT_MOUSE_DOWN)++counts->downs[e->button];if(e->type==UI_EVENT_MOUSE_UP)++counts->ups[e->button];}
    if(e->type==UI_EVENT_MOUSE_MOVE)++counts->moves;
    return false;
}
static int closef(float a,float b){return fabsf(a-b)<0.001f;}
static void anchors_and_clip(void)
{
    ui_renderer_t renderer={rect,text};ui_context_t *c=UI_Create(NULL,&renderer,NULL);assert(c);
    ui_control_t *p=UI_Add(UI_Root(c),UI_PANEL,"");assert(p);UI_SetPadding(p,0);UI_SetClipChildren(p,true);
    UI_SetRect(p,(ui_edges_t){0,0,1,1},(ui_edges_t){10,20,-10,-20});
    ui_control_t *x=UI_Add(p,UI_BUTTON,"OK");assert(x);UI_SetRect(x,(ui_edges_t){1,1,1,1},(ui_edges_t){-60,-30,20,10});
    UI_Layout(c,200,120);ui_rect_t pr=UI_GetRect(p),xr=UI_GetRect(x);
    assert(closef(pr.x,10)&&closef(pr.y,20)&&closef(pr.width,180)&&closef(pr.height,80));
    assert(closef(xr.x,130)&&closef(xr.y,70)&&closef(xr.width,80)&&closef(xr.height,40));
    UI_Draw(c);assert(rects>=2&&texts==1);assert(closef(last_clip.x,130)&&closef(last_clip.y,70)&&closef(last_clip.width,60)&&closef(last_clip.height,30));
    UI_Layout(c,300,160);xr=UI_GetRect(x);assert(closef(xr.x,230)&&closef(xr.y,110));
    assert(!UI_MouseButton(c,1,true,295,130)); /* child outside clipped panel */
    UI_Destroy(c);
}
static void containers(void)
{
    ui_context_t *c=UI_Create(NULL,NULL,NULL);assert(c);ui_control_t *box=UI_Add(UI_Root(c),UI_HBOX,"");
    UI_SetRect(box,(ui_edges_t){0,0,1,0},(ui_edges_t){0,0,0,40});UI_SetPadding(box,2);UI_SetSpacing(box,3);
    ui_control_t *a=UI_Add(box,UI_PANEL,""),*b=UI_Add(box,UI_PANEL,""),*hidden=UI_Add(box,UI_PANEL,"");
    UI_SetMinSize(a,20,10);UI_SetMinSize(b,30,10);UI_SetExpand(b,true,false);UI_SetVisible(hidden,false);
    UI_Layout(c,200,100);ui_rect_t ar=UI_GetRect(a),br=UI_GetRect(b);
    assert(closef(ar.x,2)&&closef(ar.y,2)&&closef(ar.width,20));
    assert(closef(br.x,25)&&closef(br.width,173)&&closef(br.height,36));
    assert(!UI_Reparent(box,a));assert(UI_Reparent(a,UI_Root(c)));UI_Layout(c,200,100);
    UI_Destroy(c);
}
static void input_and_lifecycle(void)
{
    ui_context_t *c=UI_Create(NULL,NULL,NULL);assert(c);ui_control_t *p=UI_Add(UI_Root(c),UI_PANEL,"");UI_SetPadding(p,0);
    UI_SetRect(p,(ui_edges_t){0,0,1,1},(ui_edges_t){0,0,0,0});UI_SetEvent(p,events,NULL);UI_SetMouseFilter(p,UI_MOUSE_PASS);
    ui_control_t *a=UI_Add(p,UI_BUTTON,"A"),*b=UI_Add(p,UI_CHECKBOX,"B");
    UI_SetRect(a,(ui_edges_t){0,0,0,0},(ui_edges_t){0,0,50,30});UI_SetRect(b,(ui_edges_t){0,0,0,0},(ui_edges_t){60,0,120,30});
    UI_SetAction(a,action,&clicks);UI_SetAction(b,action,&clicks);UI_SetEvent(a,events,NULL);UI_SetMouseFilter(a,UI_MOUSE_PASS);
    UI_Layout(c,200,100);assert(UI_MouseMove(c,10,10));assert(enters==1&&UI_GetHover(c)==a);
    assert(UI_MouseButton(c,1,true,10,10));assert(UI_GetFocus(c)==a);assert(bubbled==2);
    assert(UI_MouseMove(c,180,80));assert(exits==1);assert(UI_MouseButton(c,1,false,180,80));assert(clicks==0);
    assert(UI_MouseButton(c,1,true,10,10));assert(UI_MouseButton(c,1,false,10,10));assert(clicks==1);
    assert(UI_Key(c,UI_KEY_TAB,true,false));assert(UI_GetFocus(c)==b);
    assert(UI_Key(c,UI_KEY_SPACE,true,false));assert(UI_IsChecked(b)&&clicks==2);
    assert(UI_Key(c,UI_KEY_TAB,true,true));assert(UI_GetFocus(c)==a);
    UI_SetEnabled(a,false);assert(UI_GetFocus(c)==NULL);assert(UI_Key(c,UI_KEY_TAB,true,false));assert(UI_GetFocus(c)==b);
    UI_SetAction(b,remove_self,&clicks);assert(UI_MouseButton(c,1,true,65,5));assert(UI_MouseButton(c,1,false,65,5));assert(clicks==3&&UI_GetFocus(c)==NULL);
    UI_Destroy(c);
}
static void line_edit(void)
{
    ui_context_t *c=UI_Create(NULL,NULL,NULL);assert(c);ui_control_t *n=UI_Add(UI_Root(c),UI_LINE_EDIT,"abc");assert(n);
    UI_SetRect(n,(ui_edges_t){0,0,0,0},(ui_edges_t){0,0,160,25});UI_SetChanged(n,action,&changes);UI_SetAction(n,action,&clicks);
    UI_Layout(c,200,100);assert(!UI_WantsText(c));UI_Focus(c,n);assert(UI_GetFocus(c)==n&&UI_WantsText(c));
    assert(UI_TextInput(c,"\xc3\xa9"));assert(!strcmp(UI_GetText(n),"abc\xc3\xa9"));
    assert(UI_Key(c,UI_KEY_LEFT,true,false));assert(UI_TextInput(c,"X"));assert(!strcmp(UI_GetText(n),"abcX\xc3\xa9"));
    assert(UI_Key(c,UI_KEY_DELETE,true,false));assert(!strcmp(UI_GetText(n),"abcX"));
    assert(UI_Key(c,UI_KEY_BACKSPACE,true,false));assert(!strcmp(UI_GetText(n),"abc"));
    assert(UI_Key(c,UI_KEY_HOME,true,false));assert(UI_Key(c,UI_KEY_DELETE,true,false));assert(!strcmp(UI_GetText(n),"bc"));
    assert(!UI_TextInput(c,"\xc0\x80")&&!UI_TextInput(c,"\xf0\x90")&&!UI_TextInput(c,"\n"));assert(changes==5);
    assert(UI_Key(c,UI_KEY_END,true,false));assert(UI_TextInput(c,UI_GetText(n)));
    assert(!strcmp(UI_GetText(n),"bcbc")&&changes==6); /* input can alias current text */
    int before=clicks;assert(UI_Key(c,UI_KEY_ENTER,true,false));assert(clicks==before+1);
    UI_Remove(n);assert(!UI_WantsText(c)&&!UI_TextInput(c,"x"));UI_Destroy(c);
}
/* A proportional font: 'i' is 3 pixels, 'm' is 11, any other glyph is 7, and
 * the pair "mi" is tightened by one pixel so prefix widths are not sums. */
static float proportional_width(void *u,const char *s,size_t length)
{
    (void)u;float w=0;
    for(size_t i=0;i<length;++i){
        if(((unsigned char)s[i]&0xc0)==0x80)continue;
        w+=s[i]=='i'?3:s[i]=='m'?11:7;
        if(i&&s[i]=='i'&&s[i-1]=='m')w-=1;
    }
    return w;
}
static ui_rect_t last_thin;
static void thin_rect(void *u,ui_rect_t r,ui_rect_t clip,ui_color_t color)
{ (void)u;(void)clip;(void)color;if(r.width==1&&r.height>1)last_thin=r; }
static void proportional_text(void)
{
    ui_renderer_t renderer={thin_rect,text,proportional_width};ui_context_t *c=UI_Create(NULL,&renderer,NULL);assert(c);
    ui_control_t *box=UI_Add(UI_Root(c),UI_HBOX,"");UI_SetPadding(box,0);UI_SetSpacing(box,0);
    UI_SetRect(box,(ui_edges_t){0,0,1,0},(ui_edges_t){0,0,0,30});
    ui_control_t *narrow=UI_Add(box,UI_LABEL,"iii"),*wide=UI_Add(box,UI_LABEL,"mmm"),*button=UI_Add(box,UI_BUTTON,"mi");
    UI_SetPadding(button,5);UI_Layout(c,400,100);
    assert(closef(UI_GetRect(narrow).width,9)&&closef(UI_GetRect(wide).width,33));
    assert(closef(UI_GetRect(wide).x,9)); /* laid out by measured, not fixed, widths */
    assert(closef(UI_GetRect(button).width,13+10)); /* kerned pair plus padding */
    ui_control_t *edit=UI_Add(UI_Root(c),UI_LINE_EDIT,"mi\xc3\xa9m");assert(edit);UI_SetPadding(edit,4);
    UI_SetRect(edit,(ui_edges_t){0,0,0,0},(ui_edges_t){0,40,200,64});UI_Layout(c,400,100);
    /* Boundaries sit at 0, 11, 13, 20 and 31 pixels from the text origin, at
     * byte offsets 0, 1, 2, 4 and 5 (the third glyph is two bytes). */
    static const struct {float x;size_t caret;float caret_x;} cases[]={
        {0,0,0},{4+5,0,0},{4+6,1,11},{4+12.4f,2,13},{4+17,4,20},{4+25,4,20},{4+26,5,31},{4+150,5,31}};
    for(size_t i=0;i<sizeof(cases)/sizeof(cases[0]);++i){
        assert(UI_MouseButton(c,1,true,cases[i].x,50));assert(UI_MouseButton(c,1,false,cases[i].x,50));
        assert(UI_GetFocus(c)==edit);
        /* Typing shows where the caret landed; undo it to keep the text. */
        assert(UI_TextInput(c,"|"));const char *bar=strchr(UI_GetText(edit),'|');assert(bar);
        assert((size_t)(bar-UI_GetText(edit))==cases[i].caret);
        assert(UI_Key(c,UI_KEY_BACKSPACE,true,false));assert(!strcmp(UI_GetText(edit),"mi\xc3\xa9m"));
        last_thin=(ui_rect_t){0};UI_Draw(c);
        assert(closef(last_thin.x,4+cases[i].caret_x)); /* caret drawn at the measured prefix */
    }
    UI_Destroy(c);
}
static void scrolling(void)
{
    ui_context_t *c=UI_Create(NULL,NULL,NULL);assert(c);
    ui_control_t *s=UI_Add(UI_Root(c),UI_SCROLL,"");assert(s);UI_SetPadding(s,0);
    UI_SetRect(s,(ui_edges_t){0,0,0,0},(ui_edges_t){0,0,100,60});
    ui_control_t *list=UI_Add(s,UI_VBOX,"");UI_SetPadding(list,0);UI_SetSpacing(list,2);
    UI_SetRect(list,(ui_edges_t){0,0,1,0},(ui_edges_t){0,0,0,0});
    ui_control_t *buttons[4];for(int i=0;i<4;++i){buttons[i]=UI_Add(list,UI_BUTTON,"item");UI_SetMinSize(buttons[i],40,30);}
    UI_Layout(c,200,150);ui_rect_t a=UI_GetRect(buttons[0]),b=UI_GetRect(buttons[2]);
    assert(closef(a.y,0)&&closef(b.y,64));
    assert(UI_Scroll(c,10,10,0,40));float x,y;UI_GetScroll(s,&x,&y);assert(closef(x,0)&&closef(y,40));
    a=UI_GetRect(buttons[0]);b=UI_GetRect(buttons[2]);assert(closef(a.y,-40)&&closef(b.y,24));
    assert(!UI_MouseButton(c,1,true,10,70)); /* outside viewport clip */
    UI_SetScroll(s,0,10000);UI_GetScroll(s,&x,&y);assert(closef(y,66));
    assert(UI_Scroll(c,10,10,0,-10000));UI_GetScroll(s,&x,&y);assert(closef(y,0));
    assert(!UI_Scroll(c,150,100,0,20));UI_Destroy(c);
}
static void popups(void)
{
    ui_context_t *c=UI_Create(NULL,NULL,NULL);assert(c);int background_clicks=0,dialog_clicks=0;
    ui_control_t *bg=UI_Add(UI_Root(c),UI_BUTTON,"background");UI_SetRect(bg,(ui_edges_t){0,0,1,1},(ui_edges_t){0,0,0,0});
    UI_SetAction(bg,action,&background_clicks);
    ui_control_t *p=UI_Add(UI_Root(c),UI_POPUP,"");UI_SetPadding(p,0);UI_SetRect(p,(ui_edges_t){0,0,0,0},(ui_edges_t){20,20,120,100});
    ui_control_t *inside=UI_Add(p,UI_BUTTON,"inside");UI_SetRect(inside,(ui_edges_t){0,0,0,0},(ui_edges_t){0,0,60,30});UI_SetAction(inside,action,&dialog_clicks);
    ui_control_t *nested=UI_Add(UI_Root(c),UI_POPUP,"");UI_SetPadding(nested,0);UI_SetRect(nested,(ui_edges_t){0,0,0,0},(ui_edges_t){30,30,100,90});
    ui_control_t *nested_button=UI_Add(nested,UI_BUTTON,"nested");UI_SetRect(nested_button,(ui_edges_t){0,0,0,0},(ui_edges_t){0,0,60,30});
    UI_Layout(c,200,150);UI_Focus(c,bg);assert(UI_GetFocus(c)==bg&&!UI_CanCancel(c));
    assert(UI_OpenPopup(p,true)&&UI_GetModal(c)==p&&UI_GetFocus(c)==inside&&UI_CanCancel(c));
    UI_Focus(c,bg);assert(UI_GetFocus(c)==inside); /* modal traps programmatic focus */
    UI_SetPopupCloseOnOutside(p,false);assert(UI_MouseButton(c,1,true,180,130));assert(UI_MouseButton(c,1,false,180,130));
    assert(UI_GetModal(c)==p&&background_clicks==0);
    assert(UI_MouseButton(c,1,true,25,25));assert(UI_MouseButton(c,1,false,25,25));assert(dialog_clicks==1);
    assert(UI_OpenPopup(nested,true)&&UI_GetModal(c)==nested&&UI_GetFocus(c)==nested_button);
    assert(UI_Key(c,UI_KEY_ESCAPE,true,false)&&UI_GetModal(c)==p&&UI_GetFocus(c)==inside);
    assert(UI_Key(c,UI_KEY_ESCAPE,true,false)&&UI_GetModal(c)==p); /* repeat does not close next popup */
    assert(UI_Key(c,UI_KEY_ESCAPE,false,false)); /* release is not sent to restored focus */
    UI_SetPopupCloseOnOutside(p,true);assert(UI_MouseButton(c,1,true,180,130));assert(UI_GetModal(c)==NULL&&UI_GetFocus(c)==bg);
    assert(UI_MouseButton(c,1,false,180,130));assert(background_clicks==0); /* closing click not replayed */
    assert(UI_MouseButton(c,1,true,180,130));assert(UI_MouseButton(c,1,false,180,130));assert(background_clicks==1);
    assert(UI_OpenPopup(p,true));UI_Remove(p);assert(UI_GetModal(c)==NULL&&UI_GetFocus(c)==bg);
    assert(UI_OpenPopup(nested,true));UI_SetVisible(nested,false);assert(UI_GetModal(c)==NULL&&UI_GetFocus(c)==bg);
    assert(UI_OpenPopup(nested,false)&&UI_CanCancel(c));assert(UI_Key(c,UI_KEY_ESCAPE,true,false));assert(UI_GetModal(c)==NULL&&UI_CanCancel(c));
    assert(UI_Key(c,UI_KEY_ESCAPE,false,false)&&!UI_CanCancel(c));
    UI_Destroy(c);
}
static void pointer_capture(void)
{
    ui_context_t *c=UI_Create(NULL,NULL,NULL);assert(c);pointer_counts_t a={0},b={0};
    ui_control_t *one=UI_Add(UI_Root(c),UI_BUTTON,"A"),*two=UI_Add(UI_Root(c),UI_BUTTON,"B");
    UI_SetRect(one,(ui_edges_t){0,0,0,0},(ui_edges_t){0,0,50,30});UI_SetRect(two,(ui_edges_t){0,0,0,0},(ui_edges_t){60,0,110,30});
    UI_SetEvent(one,pointer_events,&a);UI_SetEvent(two,pointer_events,&b);UI_Layout(c,200,100);
    assert(UI_MouseButton(c,2,true,10,10));assert(UI_MouseButton(c,3,true,70,10));
    assert(UI_MouseMove(c,150,80));assert(a.moves==1&&b.moves==1);
    assert(UI_MouseButton(c,2,false,70,10));assert(UI_MouseButton(c,3,false,10,10));
    assert(a.downs[2]==1&&a.ups[2]==1&&b.downs[3]==1&&b.ups[3]==1&&a.ups[3]==0&&b.ups[2]==0);
    assert(UI_MouseButton(c,2,true,10,10));UI_Remove(one);
    assert(UI_MouseButton(c,2,false,70,10));assert(b.ups[2]==0); /* removed target's release is swallowed */
    UI_Destroy(c);
}
static void deferred_context_destruction(void)
{
    ui_context_t *c=UI_Create(NULL,NULL,NULL);assert(c);
    ui_control_t *button=UI_Add(UI_Root(c),UI_BUTTON,"destroy");UI_SetRect(button,(ui_edges_t){0,0,0,0},(ui_edges_t){0,0,100,30});
    UI_SetAction(button,destroy_context,c);UI_Layout(c,200,100);
    assert(UI_MouseButton(c,1,true,10,10));assert(UI_MouseButton(c,1,false,10,10));
    /* c is freed only as the outermost event returns; do not use it again. */
    c=UI_Create(NULL,NULL,NULL);button=UI_Add(UI_Root(c),UI_BUTTON,"destroy");
    UI_SetRect(button,(ui_edges_t){0,0,0,0},(ui_edges_t){0,0,100,30});UI_SetEvent(button,destroy_on_down,c);UI_Layout(c,200,100);
    assert(UI_MouseButton(c,1,true,10,10));
    destroy_renderer_t state={0};ui_renderer_t renderer={destroy_during_draw,NULL};
    c=UI_Create(NULL,&renderer,&state);state.context=c;
    ui_control_t *panel=UI_Add(UI_Root(c),UI_PANEL,"");UI_SetRect(panel,(ui_edges_t){0,0,1,1},(ui_edges_t){0,0,0,0});UI_Layout(c,200,100);
    UI_Draw(c);assert(state.calls==1);
}
static void custom_controls(void)
{
    ui_context_t *c=UI_Create(NULL,NULL,NULL);assert(c);
    ui_control_t *panel=UI_Add(UI_Root(c),UI_PANEL,"");UI_SetPadding(panel,0);UI_SetClipChildren(panel,true);
    UI_SetRect(panel,(ui_edges_t){0,0,0,0},(ui_edges_t){0,0,80,80});
    ui_control_t *custom=UI_Add(panel,UI_CUSTOM,"");assert(custom);UI_SetRect(custom,(ui_edges_t){0,0,0,0},(ui_edges_t){60,10,110,40});
    custom_state_t state={.context=c};UI_SetDraw(custom,custom_draw,&state);UI_SetMouseFilter(custom,UI_MOUSE_STOP);
    pointer_counts_t input={0};UI_SetEvent(custom,pointer_events,&input);UI_Layout(c,200,100);UI_Draw(c);
    assert(state.calls==1&&closef(state.rect.x,60)&&closef(state.rect.width,50));
    assert(closef(state.clip.x,60)&&closef(state.clip.width,20));
    assert(UI_MouseButton(c,2,true,65,15)&&UI_MouseButton(c,2,false,150,90));assert(input.downs[2]==1&&input.ups[2]==1);
    state.remove=true;UI_Draw(c);assert(state.calls==2);UI_Draw(c);assert(state.calls==2);UI_Destroy(c);
    c=UI_Create(NULL,NULL,NULL);custom=UI_Add(UI_Root(c),UI_CUSTOM,"");
    UI_SetRect(custom,(ui_edges_t){0,0,0,0},(ui_edges_t){0,0,50,30});
    state=(custom_state_t){.context=c,.destroy=true};UI_SetDraw(custom,custom_draw,&state);
    ui_control_t *later=UI_Add(UI_Root(c),UI_CUSTOM,"");custom_state_t after={0};UI_SetDraw(later,custom_draw,&after);
    UI_Layout(c,100,100);UI_Draw(c);assert(state.calls==1&&after.calls==0); /* context freed after draw returns */
}
/* A renderer that records what was drawn, for the widgets below. */
typedef struct {char text[48];float x,y;ui_rect_t clip;} drawn_text_t;
typedef struct {ui_rect_t rect;ui_color_t color;} drawn_rect_t;
static drawn_text_t drawn_texts[128];
static drawn_rect_t drawn_rects[256];
static int drawn_text_count,drawn_rect_count;
static void record_rect(void *u,ui_rect_t r,ui_rect_t clip,ui_color_t color)
{ (void)u;(void)clip;if(drawn_rect_count<256){drawn_rects[drawn_rect_count].rect=r;drawn_rects[drawn_rect_count].color=color;}++drawn_rect_count; }
static void record_text(void *u,float x,float y,const char *s,ui_rect_t clip,ui_color_t color)
{
    (void)u;(void)color;
    if(drawn_text_count<128){snprintf(drawn_texts[drawn_text_count].text,sizeof(drawn_texts[0].text),"%s",s);drawn_texts[drawn_text_count].x=x;drawn_texts[drawn_text_count].y=y;drawn_texts[drawn_text_count].clip=clip;}
    ++drawn_text_count;
}
static void redraw(ui_context_t *c){drawn_text_count=drawn_rect_count=0;UI_Draw(c);assert(drawn_text_count<=128&&drawn_rect_count<=256);}
static const drawn_text_t *drew(const char *text)
{for(int i=0;i<drawn_text_count;++i)if(!strcmp(drawn_texts[i].text,text))return &drawn_texts[i];return NULL;}
static int same_color(ui_color_t a,ui_color_t b){return a.r==b.r&&a.g==b.g&&a.b==b.b&&a.a==b.a;}
static const drawn_rect_t *drew_color(ui_color_t color)
{for(int i=0;i<drawn_rect_count;++i)if(same_color(drawn_rects[i].color,color))return &drawn_rects[i];return NULL;}
static int count_color(ui_color_t color)
{int n=0;for(int i=0;i<drawn_rect_count;++i)n+=same_color(drawn_rects[i].color,color);return n;}
static int same_rect(ui_rect_t r,float x,float y,float w,float h){return closef(r.x,x)&&closef(r.y,y)&&closef(r.width,w)&&closef(r.height,h);}
static void press(ui_context_t *c,float x,float y){UI_MouseMove(c,x,y);UI_MouseButton(c,1,true,x,y);UI_MouseButton(c,1,false,x,y);}
static void tap(ui_context_t *c,ui_key_t key){UI_Key(c,key,true,false);UI_Key(c,key,false,false);}
static int opens,saves,quits,undos,background;
typedef struct {int image;ui_rect_t rect,clip;} drawn_image_t;
static drawn_image_t drawn_images[64];static int drawn_image_count;
static void record_image(void *u,int image,ui_rect_t r,ui_rect_t clip)
{(void)u;if(drawn_image_count<64)drawn_images[drawn_image_count++]=(drawn_image_t){image,r,clip};}
static const drawn_image_t *drew_image(int image)
{for(int i=0;i<drawn_image_count;++i)if(drawn_images[i].image==image)return &drawn_images[i];return NULL;}
static void destroy_during_image(void *u,int image,ui_rect_t r,ui_rect_t clip)
{(void)image;(void)r;(void)clip;destroy_renderer_t *d=u;++d->calls;UI_Destroy(d->context);}

/* Default theme: padding 4, spacing 4, 8-pixel glyphs, 8-pixel lines. */
static void menus(void)
{
    ui_renderer_t renderer={record_rect,record_text};ui_context_t *c=UI_Create(NULL,&renderer,NULL);assert(c);
    ui_theme_t theme=UI_DefaultTheme();
    ui_control_t *bar=UI_Add(UI_Root(c),UI_MENU_BAR,"");assert(bar);UI_SetPadding(bar,0);UI_SetSpacing(bar,0);
    UI_SetRect(bar,(ui_edges_t){0,0,1,0},(ui_edges_t){0,0,0,16});
    ui_control_t *file=UI_Add(bar,UI_MENU,"File"),*edit=UI_Add(bar,UI_MENU,"Edit");assert(file&&edit);
    ui_control_t *item_new=UI_Add(file,UI_MENU_ITEM,"New"),*item_open=UI_Add(file,UI_MENU_ITEM,"Open");
    ui_control_t *rule=UI_Add(file,UI_SEPARATOR,""),*item_quit=UI_Add(file,UI_MENU_ITEM,"Quit");
    ui_control_t *item_undo=UI_Add(edit,UI_MENU_ITEM,"Undo");
    assert(item_new&&item_open&&rule&&item_quit&&item_undo);
    assert(UI_SetDetail(item_new,"Ctrl+N")&&!strcmp(UI_GetDetail(item_new),"Ctrl+N")&&!*UI_GetDetail(item_open));
    UI_SetAction(item_new,action,&saves);UI_SetAction(item_open,action,&opens);UI_SetAction(item_quit,action,&quits);UI_SetAction(item_undo,action,&undos);
    UI_SetEnabled(item_quit,false);UI_SetChecked(item_undo,true);assert(UI_IsChecked(item_undo)&&!UI_IsChecked(item_new));
    ui_control_t *behind=UI_Add(UI_Root(c),UI_BUTTON,"Behind");UI_SetRect(behind,(ui_edges_t){0,0,0,0},(ui_edges_t){200,200,280,230});
    UI_SetAction(behind,action,&background);
    UI_Layout(c,400,300);
    /* Titles are their text plus padding either side; dropdowns are absent. */
    assert(same_rect(UI_GetRect(file),0,0,48,16)&&same_rect(UI_GetRect(edit),48,0,48,16));
    assert(!UI_IsMenuOpen(file)&&!UI_GetModal(c));
    redraw(c);assert(drew("File")&&drew("Edit")&&!drew("New")&&!drew("Undo"));
    assert(!UI_MouseButton(c,1,true,20,28)&&!UI_MouseButton(c,1,false,20,28)&&!saves); /* where "New" will be */
    /* An item in a closed menu cannot take the focus, so no key reaches it. */
    UI_Focus(c,item_new);assert(!UI_GetFocus(c));UI_Key(c,UI_KEY_ENTER,true,false);UI_Key(c,UI_KEY_ENTER,false,false);assert(!saves);

    /* A press on a title opens the dropdown under it; the release is spent. */
    UI_MouseMove(c,10,8);assert(UI_MouseButton(c,1,true,10,8)&&UI_IsMenuOpen(file)&&UI_GetModal(c)==file);
    assert(UI_MouseButton(c,1,false,10,8)&&UI_IsMenuOpen(file)&&!UI_GetFocus(c));
    /* Widest item: mark 8 + gap 4 + "New" 24 + padding 8 + gap 16 + "Ctrl+N" 48. */
    assert(same_rect(UI_GetRect(item_new),4,20,108,16)&&same_rect(UI_GetRect(item_open),4,36,108,16));
    assert(same_rect(UI_GetRect(rule),4,52,108,9)&&same_rect(UI_GetRect(item_quit),4,61,108,16));
    redraw(c);
    assert(drew("New")&&drew("Open")&&drew("Quit")&&!drew("Undo"));
    assert(closef(drew("New")->x,20)&&closef(drew("Ctrl+N")->x,60)&&closef(drew("Ctrl+N")->y,drew("New")->y));
    assert(!drew_color(theme.button_hover)&&!drew_color(theme.check)); /* nothing highlighted yet */

    /* The pointer and the keyboard move one highlight; disabled items are skipped. */
    UI_MouseMove(c,20,28);assert(UI_GetFocus(c)==item_new);
    redraw(c);assert(drew_color(theme.button_hover)&&same_rect(drew_color(theme.button_hover)->rect,4,20,108,16));
    UI_MouseMove(c,20,44);assert(UI_GetFocus(c)==item_open);
    UI_MouseMove(c,20,70);assert(UI_GetFocus(c)==item_open&&UI_IsMenuOpen(file)); /* over disabled Quit */
    press(c,20,70);assert(!quits&&UI_IsMenuOpen(file));
    press(c,20,56);assert(UI_IsMenuOpen(file)); /* the separator */
    tap(c,UI_KEY_DOWN);assert(UI_GetFocus(c)==item_new);tap(c,UI_KEY_DOWN);assert(UI_GetFocus(c)==item_open);
    tap(c,UI_KEY_DOWN);assert(UI_GetFocus(c)==item_new);tap(c,UI_KEY_UP);assert(UI_GetFocus(c)==item_open);
    /* Enter runs the item after the menu has closed. */
    tap(c,UI_KEY_ENTER);assert(opens==1&&!UI_IsMenuOpen(file)&&!UI_GetModal(c));
    press(c,10,8);assert(UI_IsMenuOpen(file));tap(c,UI_KEY_UP);assert(UI_GetFocus(c)==item_open); /* first Up picks the last */
    press(c,20,28);assert(saves==1&&!UI_IsMenuOpen(file)&&!UI_GetModal(c));

    /* While open the menu is modal, a press elsewhere closes it and is spent. */
    press(c,10,8);assert(UI_IsMenuOpen(file));
    UI_MouseMove(c,240,215);assert(UI_MouseButton(c,1,true,240,215)&&!UI_IsMenuOpen(file));
    assert(UI_MouseButton(c,1,false,240,215)&&!background);
    press(c,240,215);assert(background==1);
    /* A second press on the title closes it; Escape closes it too. */
    press(c,10,8);assert(UI_IsMenuOpen(file));press(c,10,8);assert(!UI_IsMenuOpen(file)&&!UI_GetModal(c));
    press(c,10,8);assert(UI_CanCancel(c)&&UI_Key(c,UI_KEY_ESCAPE,true,false)&&!UI_IsMenuOpen(file));
    assert(UI_Key(c,UI_KEY_ESCAPE,false,false)&&!UI_CanCancel(c));

    /* Moving or pressing on another title switches menus. */
    press(c,10,8);UI_MouseMove(c,60,8);assert(!UI_IsMenuOpen(file)&&UI_IsMenuOpen(edit)&&UI_GetModal(c)==edit);
    assert(same_rect(UI_GetRect(item_undo),52,20,52,16)); /* mark 8 + gap 4 + "Undo" 32 + padding 8 */
    redraw(c);assert(drew("Undo")&&!drew("New")&&count_color(theme.check)==1);
    UI_MouseMove(c,10,8);assert(UI_IsMenuOpen(file)&&!UI_IsMenuOpen(edit));
    assert(UI_MouseButton(c,1,true,60,8)&&UI_IsMenuOpen(edit)&&!UI_IsMenuOpen(file)&&UI_MouseButton(c,1,false,60,8)&&UI_IsMenuOpen(edit));
    /* A resting pointer does not switch: only movement does. The pointer is
     * on the Edit title; File is opened from code. */
    UI_MouseMove(c,60,8);UI_CloseMenu(edit);assert(UI_OpenMenu(file));UI_MouseMove(c,60,8);assert(UI_IsMenuOpen(file)&&!UI_IsMenuOpen(edit));
    UI_MouseMove(c,61,8);assert(UI_IsMenuOpen(edit)&&!UI_IsMenuOpen(file));
    /* Left and Right walk the bar, wrapping, and highlight the first item. */
    tap(c,UI_KEY_RIGHT);assert(UI_IsMenuOpen(file)&&UI_GetFocus(c)==item_new);
    tap(c,UI_KEY_RIGHT);assert(UI_IsMenuOpen(edit)&&UI_GetFocus(c)==item_undo);
    tap(c,UI_KEY_LEFT);assert(UI_IsMenuOpen(file)&&!UI_IsMenuOpen(edit));
    /* Space runs an item as Enter does. */
    tap(c,UI_KEY_RIGHT);UI_Key(c,UI_KEY_SPACE,true,false);assert(undos==1&&!UI_GetModal(c));

    /* Opening and closing from code; a disabled or hidden menu stays shut. */
    assert(UI_OpenMenu(edit)&&UI_IsMenuOpen(edit)&&UI_OpenMenu(edit));UI_CloseMenu(edit);assert(!UI_IsMenuOpen(edit)&&!UI_GetModal(c));
    UI_SetEnabled(edit,false);assert(!UI_OpenMenu(edit));press(c,60,8);assert(!UI_IsMenuOpen(edit));UI_SetEnabled(edit,true);
    assert(!UI_OpenMenu(item_new)&&!UI_OpenMenu(NULL)&&!UI_IsMenuOpen(bar));
    /* Hiding or removing an open menu takes it off the modal stack. */
    assert(UI_OpenMenu(file));UI_SetVisible(bar,false);assert(!UI_IsMenuOpen(file)&&!UI_GetModal(c));UI_SetVisible(bar,true);
    assert(UI_OpenMenu(edit));UI_Remove(edit);assert(!UI_GetModal(c));

    /* A menu outside a bar has no title and opens at a point, kept on screen. */
    ui_control_t *context=UI_Add(UI_Root(c),UI_MENU,"");ui_control_t *cut=UI_Add(context,UI_MENU_ITEM,"Cut"),*paste=UI_Add(context,UI_MENU_ITEM,"Paste");
    assert(context&&cut&&paste);UI_SetAction(paste,remove_self,&quits);UI_Layout(c,400,300);
    assert(same_rect(UI_GetRect(context),0,0,0,0)&&!UI_MouseButton(c,1,true,300,150)&&!UI_MouseButton(c,1,false,300,150)); /* nothing to press while closed */
    assert(!UI_OpenMenuAt(context,NAN,5)&&UI_OpenMenuAt(context,100,120)&&UI_IsMenuOpen(context));
    assert(same_rect(UI_GetRect(cut),104,124,60,16)&&same_rect(UI_GetRect(paste),104,140,60,16)); /* "Paste" 40 + 20 */
    assert(UI_OpenMenuAt(context,390,290)); /* 68 wide, 40 high: moved left, and above the point */
    assert(same_rect(UI_GetRect(cut),336,254,60,16));
    redraw(c);assert(drew("Cut")&&drew("Paste")&&drew("File"));
    /* An action may remove its own item. */
    press(c,350,276);assert(quits==1&&!UI_IsMenuOpen(context)&&!UI_GetModal(c));
    UI_Destroy(c);
}
static void lists(void)
{
    ui_renderer_t renderer={record_rect,record_text};ui_context_t *c=UI_Create(NULL,&renderer,NULL);assert(c);
    ui_theme_t theme=UI_DefaultTheme();
    int selections=0,activations=0;
    ui_control_t *list=UI_Add(UI_Root(c),UI_LIST,"");assert(list);
    UI_SetRect(list,(ui_edges_t){0,0,0,0},(ui_edges_t){10,10,110,58}); /* rows are 12 high: four fit */
    UI_SetChanged(list,action,&selections);UI_SetAction(list,action,&activations);
    static const char *const names[]={"alpha","bravo","charlie","delta","echo","foxtrot","golf","hotel","india","juliet"};
    for(int i=0;i<10;++i)assert(UI_ListAdd(list,names[i]));
    assert(!UI_ListAdd(list,NULL)&&!UI_ListAdd(UI_Root(c),"x")&&UI_ListCount(list)==10&&UI_ListCount(UI_Root(c))==0);
    assert(!strcmp(UI_ListItem(list,2),"charlie")&&!UI_ListItem(list,10)&&UI_ListSelected(list)==-1);
    UI_Layout(c,200,100);
    redraw(c);assert(drew("alpha")&&drew("delta")&&!drew("echo")&&closef(drew("bravo")->x,14)&&closef(drew("bravo")->y,24));
    assert(!drew_color(theme.selection));

    /* A click selects and focuses; a quick second click activates. */
    UI_SetTime(c,1.0);press(c,50,40);assert(UI_ListSelected(list)==2&&selections==1&&!activations&&UI_GetFocus(c)==list);
    redraw(c);assert(drew_color(theme.selection)&&same_rect(drew_color(theme.selection)->rect,10,34,100,12));
    UI_SetTime(c,2.0);press(c,50,40);assert(selections==1&&!activations); /* too slow */
    UI_SetTime(c,2.2);press(c,50,40);assert(activations==1);
    UI_SetTime(c,2.3);press(c,50,40);assert(activations==1); /* a third click starts over */
    UI_SetTime(c,2.4);press(c,50,28);assert(UI_ListSelected(list)==1&&selections==2&&activations==1); /* another row */
    press(c,50,200);assert(UI_ListSelected(list)==1); /* outside */

    /* Keys move the selection and keep it in view. */
    float sx,sy;
    UI_Focus(c,list);tap(c,UI_KEY_DOWN);assert(UI_ListSelected(list)==2&&selections==3);
    tap(c,UI_KEY_END);assert(UI_ListSelected(list)==9&&selections==4);
    redraw(c);assert(drew("juliet")&&!drew("alpha")&&closef(drew("juliet")->y,48)); /* scrolled by 72 */
    tap(c,UI_KEY_DOWN);assert(UI_ListSelected(list)==9&&selections==4); /* already at the end */
    tap(c,UI_KEY_HOME);assert(UI_ListSelected(list)==0);redraw(c);assert(drew("alpha")&&closef(drew("alpha")->y,12));
    tap(c,UI_KEY_PAGE_DOWN);assert(UI_ListSelected(list)==3);tap(c,UI_KEY_PAGE_DOWN);assert(UI_ListSelected(list)==6);
    tap(c,UI_KEY_PAGE_UP);assert(UI_ListSelected(list)==3);tap(c,UI_KEY_UP);assert(UI_ListSelected(list)==2);
    int before=activations;tap(c,UI_KEY_ENTER);assert(activations==before+1);

    /* The wheel scrolls the list under the pointer, within its extent. */
    tap(c,UI_KEY_HOME);
    assert(UI_Scroll(c,50,30,0,24));redraw(c);assert(!drew("alpha")&&!drew("bravo")&&closef(drew("charlie")->y,12));
    press(c,50,16);assert(UI_ListSelected(list)==2);
    assert(UI_Scroll(c,50,30,0,1000));redraw(c);assert(closef(drew("juliet")->y,48));
    assert(UI_Scroll(c,50,30,0,-5000));redraw(c);assert(closef(drew("alpha")->y,12));
    assert(!UI_Scroll(c,150,90,0,24));
    /* The scroll thumb is drawn only when the rows overflow. */
    assert(count_color(theme.outline)==1);
    UI_GetScroll(list,&sx,&sy);assert(sx==0&&sy==0); /* that accessor is for scroll containers */

    /* Selecting from code is silent; out-of-range requests are ignored. */
    before=selections;UI_ListSelect(list,7);assert(UI_ListSelected(list)==7&&selections==before);
    redraw(c);assert(drew("hotel"));
    UI_ListSelect(list,99);UI_ListSelect(list,-2);assert(UI_ListSelected(list)==7);
    UI_ListSelect(list,-1);assert(UI_ListSelected(list)==-1);
    before=activations;tap(c,UI_KEY_ENTER);assert(activations==before); /* nothing selected: no activation */
    tap(c,UI_KEY_UP);assert(UI_ListSelected(list)==9); /* Up from nothing picks the last row */
    UI_ListClear(list);assert(UI_ListCount(list)==0&&UI_ListSelected(list)==-1);
    tap(c,UI_KEY_DOWN);assert(UI_ListSelected(list)==-1);
    redraw(c);assert(!drew("alpha")&&count_color(theme.outline)==0);
    for(int i=0;i<3;++i)assert(UI_ListAdd(list,names[i]));
    redraw(c);assert(drew("charlie")&&count_color(theme.outline)==0);
    /* A row can carry detail text, drawn right-aligned on the row's line:
     * the list ends at x 110, less padding 4, a 4-pixel margin and 6 glyphs. */
    assert(UI_ListAddDetail(list,"delta","Ctrl+D")&&UI_ListAddDetail(list,"echo",NULL)&&UI_ListAddDetail(list,"foxtrot",""));
    assert(!strcmp(UI_ListDetail(list,3),"Ctrl+D")&&!*UI_ListDetail(list,0)&&!*UI_ListDetail(list,4)&&!*UI_ListDetail(list,5)&&!*UI_ListDetail(list,99));
    redraw(c);assert(drew("delta")&&drew("Ctrl+D")&&closef(drew("Ctrl+D")->x,110-4-4-48)&&closef(drew("Ctrl+D")->y,drew("delta")->y));
    for(int i=0;i<40;++i)assert(UI_ListAddDetail(list,"more","x")); /* growth keeps both arrays in step */
    assert(UI_ListCount(list)==46&&!strcmp(UI_ListDetail(list,45),"x")&&!strcmp(UI_ListDetail(list,3),"Ctrl+D"));
    UI_ListClear(list);assert(UI_ListCount(list)==0&&!*UI_ListDetail(list,3));
    /* A list filled and given a selection before it has ever been laid out,
     * as inside a popup that is still closed, starts at its first row. */
    ui_control_t *late=UI_Add(UI_Root(c),UI_LIST,"");UI_SetRect(late,(ui_edges_t){0,0,0,0},(ui_edges_t){120,10,190,58});
    for(int i=0;i<10;++i)assert(UI_ListAdd(late,names[i]));
    UI_ListSelect(late,0);UI_Layout(c,200,100);redraw(c);
    assert(drew("alpha")&&closef(drew("alpha")->y,12)&&UI_ListSelected(late)==0);
    UI_ListSelect(late,9);redraw(c);assert(drew("juliet")&&!drew("alpha")); /* laid out now, so this one scrolls */
    UI_Destroy(c);
}
static void tooltips(void)
{
    ui_renderer_t renderer={record_rect,record_text};ui_context_t *c=UI_Create(NULL,&renderer,NULL);assert(c);
    ui_theme_t theme=UI_DefaultTheme();
    ui_control_t *save=UI_Add(UI_Root(c),UI_BUTTON,"Save");UI_SetRect(save,(ui_edges_t){0,0,0,0},(ui_edges_t){10,10,70,30});
    ui_control_t *group=UI_Add(UI_Root(c),UI_PANEL,"");UI_SetRect(group,(ui_edges_t){0,0,0,0},(ui_edges_t){100,10,190,90});
    ui_control_t *inner=UI_Add(group,UI_BUTTON,"Tool");UI_SetRect(inner,(ui_edges_t){0,0,0,0},(ui_edges_t){0,0,40,20});
    ui_control_t *corner=UI_Add(UI_Root(c),UI_BUTTON,"X");UI_SetRect(corner,(ui_edges_t){1,1,1,1},(ui_edges_t){-20,-20,0,0});
    assert(UI_SetTooltip(save,"Save the map")&&UI_SetTooltip(group,"Tools")&&UI_SetTooltip(corner,"Corner tip"));
    UI_Layout(c,200,100);
    /* It appears once the pointer has rested, and follows the clock. */
    UI_SetTime(c,10);UI_MouseMove(c,30,20);assert(!UI_GetTooltip(c));
    redraw(c);assert(!drew("Save the map"));
    UI_SetTime(c,10.4);assert(!UI_GetTooltip(c));
    UI_SetTime(c,10.6);assert(UI_GetTooltip(c)==save);
    redraw(c);assert(drew("Save the map")&&closef(drew("Save the map")->x,30+12+4)&&closef(drew("Save the map")->y,20+18+4));
    assert(drew_color(theme.tooltip)&&same_rect(drew_color(theme.tooltip)->rect,42,38,104,16));
    UI_MouseMove(c,34,22);assert(UI_GetTooltip(c)==save); /* moving within the control keeps it */
    /* A press hides it until the pointer has been somewhere else. */
    UI_MouseButton(c,1,true,34,22);assert(!UI_GetTooltip(c));UI_MouseButton(c,1,false,34,22);
    UI_SetTime(c,20);assert(!UI_GetTooltip(c));
    UI_MouseMove(c,90,50);assert(!UI_GetTooltip(c));UI_SetTime(c,30);assert(!UI_GetTooltip(c)); /* nothing there */
    UI_MouseMove(c,30,20);assert(!UI_GetTooltip(c));UI_SetTime(c,30.5);assert(UI_GetTooltip(c)==save);
    /* A control without its own tooltip shows the nearest ancestor's. */
    UI_MouseMove(c,120,20);UI_SetTime(c,31.1);assert(UI_GetTooltip(c)==group);
    assert(UI_SetTooltip(inner,"Knife"));assert(UI_GetTooltip(c)==inner);
    assert(UI_SetTooltip(inner,""));assert(UI_GetTooltip(c)==group);
    assert(UI_SetTooltip(group,NULL));assert(!UI_GetTooltip(c));
    /* Near the corner the box stays on screen: left of the edge, above the pointer. */
    UI_MouseMove(c,190,90);UI_SetTime(c,40);assert(UI_GetTooltip(c)==corner);
    redraw(c);const drawn_rect_t *box=drew_color(theme.tooltip);assert(box);
    assert(box->rect.x>=0&&box->rect.x+box->rect.width<=200.001f&&box->rect.y>=0&&box->rect.y+box->rect.height<=100.001f);
    assert(box->rect.y+box->rect.height<=90);
    /* Without a clock it never shows. */
    ui_context_t *still=UI_Create(NULL,&renderer,NULL);ui_control_t *b=UI_Add(UI_Root(still),UI_BUTTON,"B");
    UI_SetRect(b,(ui_edges_t){0,0,0,0},(ui_edges_t){0,0,50,20});UI_SetTooltip(b,"Never");UI_Layout(still,100,100);
    UI_MouseMove(still,10,10);assert(!UI_GetTooltip(still));UI_SetTime(still,NAN);assert(!UI_GetTooltip(still));
    UI_Destroy(still);UI_Destroy(c);
}
static void dialogs(void)
{
    ui_renderer_t renderer={record_rect,record_text};ui_context_t *c=UI_Create(NULL,&renderer,NULL);assert(c);
    ui_theme_t theme=UI_DefaultTheme();
    int accepted=0,cancelled=0;ui_dialog_t dialog;
    assert(!UI_AddDialog(NULL,"x",100,100,&dialog)&&!dialog.popup&&!UI_AddDialog(UI_Root(c),"x",0,100,&dialog)&&!UI_AddDialog(UI_Root(c),"x",100,NAN,&dialog));
    assert(!UI_AddDialog(UI_Root(c),"x",100,100,NULL)&&!UI_AddDialogButton(NULL,"x",NULL,NULL));
    ui_control_t *behind=UI_Add(UI_Root(c),UI_BUTTON,"Behind");UI_SetRect(behind,(ui_edges_t){0,0,0,0},(ui_edges_t){0,0,60,20});
    UI_SetAction(behind,action,&background);background=0;
    assert(UI_AddDialog(UI_Root(c),"Open map",200,120,&dialog)&&dialog.popup&&dialog.title&&dialog.body&&dialog.buttons);
    ui_control_t *ok=UI_AddDialogButton(&dialog,"OK",action,&accepted),*cancel=UI_AddDialogButton(&dialog,"Cancel",action,&cancelled);
    ui_control_t *field=UI_Add(dialog.body,UI_LINE_EDIT,"start");assert(ok&&cancel&&field);
    UI_Layout(c,400,300);
    redraw(c);assert(!drew("Open map")&&!drew_color(theme.dim)); /* hidden until opened */
    assert(UI_OpenPopup(dialog.popup,true)&&UI_GetModal(c)==dialog.popup&&UI_GetFocus(c)==field);
    /* Centred; title on top, body between, buttons right-aligned at the bottom. */
    assert(same_rect(UI_GetRect(dialog.popup),100,90,200,120));
    assert(same_rect(UI_GetRect(dialog.title),108,98,184,8)&&same_rect(UI_GetRect(dialog.body),108,114,184,64));
    assert(same_rect(UI_GetRect(dialog.buttons),108,186,184,16));
    assert(same_rect(UI_GetRect(cancel),220,186,72,16)&&same_rect(UI_GetRect(ok),144,186,72,16));
    redraw(c);assert(drew("Open map")&&drew("OK")&&drew("Cancel"));
    assert(drew_color(theme.dim)&&same_rect(drew_color(theme.dim)->rect,0,0,400,300));
    /* It is modal and stays open when the outside is pressed. */
    press(c,30,10);assert(!background&&UI_GetModal(c)==dialog.popup);
    press(c,250,194);assert(cancelled==1&&UI_GetModal(c)==dialog.popup); /* buttons do what their actions say */
    UI_ClosePopup(dialog.popup);assert(!UI_GetModal(c));press(c,30,10);assert(background==1);
    assert(UI_OpenPopup(dialog.popup,true));UI_Key(c,UI_KEY_ESCAPE,true,false);UI_Key(c,UI_KEY_ESCAPE,false,false);assert(!UI_GetModal(c));
    UI_Destroy(c);
}
static void checked_buttons(void)
{
    ui_renderer_t renderer={record_rect,record_text};ui_context_t *c=UI_Create(NULL,&renderer,NULL);assert(c);
    ui_theme_t theme=UI_DefaultTheme();int pressed=0;
    ui_control_t *tool=UI_Add(UI_Root(c),UI_BUTTON,"Knife"),*label=UI_Add(UI_Root(c),UI_LABEL,"Text");
    UI_SetRect(tool,(ui_edges_t){0,0,0,0},(ui_edges_t){10,10,70,30});UI_SetAction(tool,action,&pressed);UI_Layout(c,200,100);
    redraw(c);assert(!drew_color(theme.button_checked)&&!UI_IsChecked(tool));
    UI_SetChecked(tool,true);assert(UI_IsChecked(tool));
    redraw(c);assert(drew_color(theme.button_checked)&&same_rect(drew_color(theme.button_checked)->rect,10,10,60,20));
    /* A button shows the state it is given; activating it does not flip it. */
    press(c,30,20);assert(pressed==1&&UI_IsChecked(tool));
    UI_SetChecked(tool,false);assert(!UI_IsChecked(tool));
    UI_SetChecked(label,true);assert(!UI_IsChecked(label)); /* not a checkable kind */
    UI_Destroy(c);
}
/* A list shown as a grid: cells of 50 by 40 in a list 204 wide and 100 high
 * make four columns, with ten items in three rows of which two and a half
 * show. Default theme: padding 4, 8-pixel glyphs and lines. */
static void grids(void)
{
    ui_renderer_t renderer={record_rect,record_text,NULL,record_image};ui_context_t *c=UI_Create(NULL,&renderer,NULL);assert(c);
    ui_theme_t theme=UI_DefaultTheme();
    int selections=0,activations=0;
    ui_control_t *list=UI_Add(UI_Root(c),UI_LIST,"");assert(list);
    UI_SetRect(list,(ui_edges_t){0,0,0,0},(ui_edges_t){10,10,214,110});
    UI_SetChanged(list,action,&selections);UI_SetAction(list,action,&activations);
    UI_ListSetGrid(list,50,40);
    static const char *const names[]={"ab","bravo","cd","delta","echo","longlongname","golf","hotel","india","juliet"};
    for(int i=0;i<10;++i)assert(UI_ListAddImage(list,names[i],i==3?0:100+i));
    assert(!UI_ListAddImage(list,NULL,1)&&!UI_ListAddImage(UI_Root(c),"x",1)&&UI_ListCount(list)==10);
    assert(UI_ListImage(list,0)==100&&UI_ListImage(list,3)==0&&UI_ListImage(list,9)==109&&UI_ListImage(list,10)==0&&UI_ListImage(UI_Root(c),0)==0);
    /* Before it has been laid out the grid has no width; it is one column until then. */
    UI_Focus(c,list);UI_ListSelect(list,0);tap(c,UI_KEY_DOWN);assert(UI_ListSelected(list)==1);UI_ListSelect(list,-1);UI_Focus(c,NULL);selections=0;
    UI_Layout(c,300,200);UI_SetTime(c,1.0);UI_MouseMove(c,250,150);
    drawn_image_count=0;redraw(c);assert(drawn_text_count==10); /* each name once */
    /* A picture above each name: 20 square, centred in the cell, clipped to it. */
    const drawn_image_t *first=drew_image(100),*sixth=drew_image(105);
    assert(first&&closef(first->rect.x,25)&&closef(first->rect.y,14)&&closef(first->rect.width,20)&&closef(first->rect.height,20));
    assert(closef(first->clip.x,10)&&closef(first->clip.width,50)&&closef(first->clip.height,40));
    assert(sixth&&closef(sixth->rect.x,10+50+15)&&closef(sixth->rect.y,10+40+4));
    /* No picture for an item without one, nor for rows out of view; the third row is cut off at the bottom. */
    assert(!drew_image(0)&&drew_image(108)&&closef(drew_image(108)->clip.height,20)&&drawn_image_count==9);
    /* A short name is centred under its picture; a long one starts at the cell's edge and is cut at the other. */
    const drawn_text_t *ab=drew("ab"),*longer=drew("longlongname");
    assert(ab&&closef(ab->x,10+17)&&closef(ab->y,10+28));
    assert(longer&&closef(longer->x,10+50+4)&&closef(longer->y,10+40+28)&&closef(longer->clip.x,10+50+4)&&closef(longer->clip.width,42));
    /* A press picks the cell under it; the margin beside the last column and an empty cell pick nothing. */
    press(c,10+50+25,10+40+20);assert(UI_ListSelected(list)==5&&selections==1&&UI_ListItemAt(list,10+50+25,10+40+20)==5);
    press(c,10+201,30);assert(UI_ListSelected(list)==5&&selections==1&&UI_ListItemAt(list,10+201,30)==-1);
    press(c,10+3*50+25,10+80+10);assert(UI_ListSelected(list)==5&&UI_ListItemAt(list,10+3*50+25,10+80+10)==-1);
    assert(UI_ListItemAt(list,5,30)==-1&&UI_ListItemAt(list,30,5)==-1&&UI_ListItemAt(list,30,111)==-1&&UI_ListItemAt(UI_Root(c),30,30)==-1);
    redraw(c);assert(count_color(theme.selection)==1&&closef(drew_color(theme.selection)->rect.x,60)&&closef(drew_color(theme.selection)->rect.width,50)&&closef(drew_color(theme.selection)->rect.height,40));
    /* A second press on the same cell soon after activates it. */
    UI_SetTime(c,1.2);press(c,10+50+25,10+40+20);assert(activations==1);
    /* The arrows move by cell: across with Left and Right, by a whole row with Up and Down. */
    UI_Focus(c,list);
    tap(c,UI_KEY_RIGHT);assert(UI_ListSelected(list)==6);tap(c,UI_KEY_LEFT);tap(c,UI_KEY_LEFT);assert(UI_ListSelected(list)==4);
    tap(c,UI_KEY_LEFT);assert(UI_ListSelected(list)==3); /* and on to the row above */
    tap(c,UI_KEY_DOWN);assert(UI_ListSelected(list)==7);tap(c,UI_KEY_DOWN);assert(UI_ListSelected(list)==7); /* nothing below it */
    tap(c,UI_KEY_UP);tap(c,UI_KEY_UP);assert(UI_ListSelected(list)==3);tap(c,UI_KEY_UP);assert(UI_ListSelected(list)==3);
    tap(c,UI_KEY_HOME);assert(UI_ListSelected(list)==0);tap(c,UI_KEY_LEFT);assert(UI_ListSelected(list)==0);
    tap(c,UI_KEY_PAGE_DOWN);assert(UI_ListSelected(list)==4);tap(c,UI_KEY_PAGE_UP);assert(UI_ListSelected(list)==0); /* a page is one row less than fits */
    /* Reaching the last row scrolls it into view: 120 of content in 100. */
    tap(c,UI_KEY_END);assert(UI_ListSelected(list)==9);tap(c,UI_KEY_RIGHT);assert(UI_ListSelected(list)==9);
    drawn_image_count=0;redraw(c);assert(drew("juliet")&&closef(drew("juliet")->y,10+80-20+28)&&closef(drew_image(100)->rect.y,14-20));
    assert(closef(drew_image(100)->clip.y,10)&&closef(drew_image(100)->clip.height,20));
    /* The wheel scrolls by rows of cells, within the same extent. */
    assert(UI_Scroll(c,50,50,0,-500));redraw(c);assert(closef(drew("ab")->y,10+28));
    assert(UI_Scroll(c,50,50,0,500));redraw(c);assert(closef(drew("ab")->y,10+28-20));
    /* The scroll thumb covers the part in view: 100 of 120, so 83 of the 100 pixels. */
    assert(count_color(theme.outline)==1&&closef(drew_color(theme.outline)->rect.height,100.0f*100/120));
    /* Up from nothing picks the last item, Down the first. */
    UI_ListSelect(list,-1);tap(c,UI_KEY_UP);assert(UI_ListSelected(list)==9);UI_ListSelect(list,-1);tap(c,UI_KEY_DOWN);assert(UI_ListSelected(list)==0);
    UI_ListSelect(list,-1);tap(c,UI_KEY_RIGHT);assert(UI_ListSelected(list)==0);UI_ListSelect(list,-1);tap(c,UI_KEY_LEFT);assert(UI_ListSelected(list)==9);
    /* A narrower list has fewer columns: two fit in 104. */
    UI_SetRect(list,(ui_edges_t){0,0,0,0},(ui_edges_t){10,10,114,110});UI_Layout(c,300,200);
    UI_ListSelect(list,0);tap(c,UI_KEY_DOWN);assert(UI_ListSelected(list)==2);assert(UI_ListItemAt(list,10+75,10+20)==1);
    /* Narrower than a cell, there is still one column. */
    UI_SetRect(list,(ui_edges_t){0,0,0,0},(ui_edges_t){10,10,40,110});UI_Layout(c,300,200);
    UI_ListSelect(list,0);tap(c,UI_KEY_DOWN);assert(UI_ListSelected(list)==1);
    /* Back to rows: the items are lines of text again, and Left and Right do nothing. */
    UI_SetRect(list,(ui_edges_t){0,0,0,0},(ui_edges_t){10,10,214,110});UI_Layout(c,300,200);
    UI_ListSetGrid(list,0,40);UI_ListSelect(list,2);
    drawn_image_count=0;redraw(c);assert(!drawn_image_count&&closef(drew("ab")->y,12)&&closef(drew("bravo")->y,24));
    assert(UI_Key(c,UI_KEY_RIGHT,true,false));UI_Key(c,UI_KEY_RIGHT,false,false);assert(UI_ListSelected(list)==2);
    tap(c,UI_KEY_DOWN);assert(UI_ListSelected(list)==3);tap(c,UI_KEY_END);tap(c,UI_KEY_DOWN);assert(UI_ListSelected(list)==9);
    UI_ListSetGrid(list,50,NAN);tap(c,UI_KEY_UP);assert(UI_ListSelected(list)==8);
    UI_ListSetGrid(list,50,0);redraw(c);assert(drew("juliet")&&drawn_text_count>=3);tap(c,UI_KEY_UP);assert(UI_ListSelected(list)==7);
    /* Only a list can be a grid: another control is left alone. */
    ui_control_t *scroller=UI_Add(UI_Root(c),UI_SCROLL,""),*tall=UI_Add(scroller,UI_PANEL,"");float sx,sy;
    UI_SetRect(scroller,(ui_edges_t){0,0,0,0},(ui_edges_t){220,10,290,60});UI_SetMinSize(tall,40,300);
    UI_Layout(c,300,200);UI_SetScroll(scroller,0,30);UI_ListSetGrid(scroller,50,40);UI_GetScroll(scroller,&sx,&sy);assert(sy==30);
    UI_Remove(scroller);UI_Layout(c,300,200);
    /* Clearing and refilling a grid. */
    UI_ListSetGrid(list,50,40);UI_ListClear(list);assert(UI_ListCount(list)==0);tap(c,UI_KEY_RIGHT);assert(UI_ListSelected(list)==-1);
    for(int i=0;i<40;++i)assert(UI_ListAddImage(list,"x",i+1));
    UI_ListSelect(list,39);drawn_image_count=0;redraw(c);assert(drew_image(40)&&!drew_image(1)&&UI_ListImage(list,39)==40);
    UI_Destroy(c);
    /* A host may tear the interface down from inside the picture callback. */
    destroy_renderer_t state={0};ui_renderer_t fragile={record_rect,record_text,NULL,destroy_during_image};
    c=UI_Create(NULL,&fragile,&state);assert(c);state.context=c;
    list=UI_Add(UI_Root(c),UI_LIST,"");UI_SetRect(list,(ui_edges_t){0,0,0,0},(ui_edges_t){10,10,214,110});UI_ListSetGrid(list,50,40);
    for(int i=0;i<10;++i)assert(UI_ListAddImage(list,names[i],100+i));
    UI_Layout(c,300,200);UI_Draw(c);assert(state.calls==1);
}
int main(void){menus();lists();grids();tooltips();dialogs();checked_buttons();anchors_and_clip();containers();input_and_lifecycle();line_edit();proportional_text();scrolling();popups();pointer_capture();deferred_context_destruction();custom_controls();puts("retained UI control tests passed");return 0;}
