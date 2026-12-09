/* SPDX-License-Identifier: GPL-2.0-or-later
 * QuiverScript: C-style function declarations compiled to QuakeC. */
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <process.h>
#include <windows.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/wait.h>
#include <unistd.h>
#define MKDIR(p) mkdir((p), 0755)
#endif

#include "../Quake/node_components.h"

#define PATH_CAP 4096
#define TOKEN_CAP 4096

typedef struct { char *text; int line; } token_t;
typedef struct { token_t *items; size_t count, capacity; } tokens_t;
static const char *source_name;
static void error_at(int line, const char *message) { fprintf(stderr, "%s:%d: %s\n", source_name ? source_name : "quiverscript", line, message); }
static int path_join(char *dst, const char *a, const char *b) {
    int n=snprintf(dst, PATH_CAP, "%s/%s", a, b); return n>=0 && n<PATH_CAP;
}
static int absolute_path(char *dst, const char *path) {
#ifdef _WIN32
    return _fullpath(dst, path, PATH_CAP) != NULL;
#else
    if (path[0]=='/') {int n=snprintf(dst,PATH_CAP,"%s",path);return n>=0 && n<PATH_CAP;}
    char cwd[PATH_CAP];return getcwd(cwd,sizeof(cwd)) && path_join(dst,cwd,path);
#endif
}
static int make_dir(const char *path) {
    if (!MKDIR(path) || errno==EEXIST) return 1;
    fprintf(stderr, "Cannot create %s: %s\n", path, strerror(errno)); return 0;
}
static char *read_file(const char *path) {
    FILE *f=fopen(path,"rb"); long n; char *s;
    if (!f) { fprintf(stderr,"Cannot read %s: %s\n",path,strerror(errno)); return NULL; }
    if (fseek(f,0,SEEK_END) || (n=ftell(f))<0 || n>16*1024*1024 || fseek(f,0,SEEK_SET)) { fclose(f); return NULL; }
    s=malloc((size_t)n+1); if (!s) { fclose(f); return NULL; }
    if (fread(s,1,(size_t)n,f)!=(size_t)n) { free(s); fclose(f); return NULL; }
    s[n]=0; fclose(f); return s;
}
static int copy_file(const char *src,const char *dst) {
    FILE *in=fopen(src,"rb"), *out=NULL; char buf[16384]; size_t n; int ok=1;
    if (!in || !(out=fopen(dst,"wb"))) { fprintf(stderr,"Cannot copy %s to %s: %s\n",src,dst,strerror(errno)); if(in)fclose(in); return 0; }
    while ((n=fread(buf,1,sizeof(buf),in))) if (fwrite(buf,1,n,out)!=n) {ok=0;break;}
    if (ferror(in)) ok=0;
    if (fclose(out)) ok=0;
    fclose(in); if (!ok) fprintf(stderr,"Failed copying %s\n",src); return ok;
}
static int add_token(tokens_t *t,const char *start,size_t len,int line) {
    if(len>=TOKEN_CAP) {error_at(line,"token too long");return 0;}
    if(t->count==t->capacity) {size_t c=t->capacity?t->capacity*2:128; token_t *p=realloc(t->items,c*sizeof(*p)); if(!p)return 0;t->items=p;t->capacity=c;}
    char *s=malloc(len+1);if(!s)return 0;memcpy(s,start,len);s[len]=0;t->items[t->count++]=(token_t){s,line};return 1;
}
static void free_tokens(tokens_t *t) {for(size_t i=0;i<t->count;i++)free(t->items[i].text);free(t->items);}
static int tokenize(const char *p,tokens_t *t) {
    int line=1;
    while(*p) {
        if(isspace((unsigned char)*p)) {if(*p=='\n')line++;p++;continue;}
        if(p[0]=='/'&&p[1]=='/') {while(*p&&*p!='\n')p++;continue;}
        if(p[0]=='/'&&p[1]=='*') {int start=line;p+=2;while(*p&&!(p[0]=='*'&&p[1]=='/')) {if(*p=='\n')line++;p++;}if(!*p){error_at(start,"unterminated comment");return 0;}p+=2;continue;}
        const char *start=p;int at=line;
        if(isalpha((unsigned char)*p)||*p=='_') {while(isalnum((unsigned char)*p)||*p=='_')p++;}
        else if(*p=='$'&&(isalpha((unsigned char)p[1])||p[1]=='_')) {p++;while(isalnum((unsigned char)*p)||*p=='_')p++;}
        else if(isdigit((unsigned char)*p)||(*p=='.'&&isdigit((unsigned char)p[1]))) {
            char *end; (void)strtod(p,&end); if(end==p){error_at(at,"invalid number");return 0;}p=end;
        } else if(*p=='"'||*p=='\'') {
            char quote=*p++;while(*p&&*p!=quote) {if(*p=='\n'){error_at(at,"newline in literal");return 0;}if(*p=='\\'&&p[1])p++;p++;}
            if(!*p){error_at(at,"unterminated literal");return 0;}p++;
        } else if(p[0]=='-'&&p[1]=='>') {p+=2;
        } else if(strchr("{}()[];,.+-*/%=!<>|&",*p)) {
            p++;if((*p=='='&&strchr("+-*/%=!<>",p[-1]))||(*p==p[-1]&&strchr("&|+-",*p)))p++;
        } else {error_at(at,"invalid character");return 0;}
        if(!add_token(t,start,(size_t)(p-start),at))return 0;
    }
    return 1;
}
static int is_type(const char *s) {return !strcmp(s,"void")||!strcmp(s,"float")||!strcmp(s,"bool")||!strcmp(s,"vector")||!strcmp(s,"string")||!strcmp(s,"entity");}
static const char *mapped(const char *s) {if(!strcmp(s,"bool"))return "float";if(!strcmp(s,"true"))return "1";if(!strcmp(s,"false"))return "0";return s;}
static int is_ident(const char *s) {if(!isalpha((unsigned char)*s)&&*s!='_')return 0;for(s++;*s;s++)if(!isalnum((unsigned char)*s)&&*s!='_')return 0;return 1;}
/* What the script declares for the engine's ECS, written out at the end as
 * the function the engine calls when the game code is loaded. */
#define SYSTEM_CAP 64
#define QUERY_CAP 8
typedef struct { const char *name,*with[QUERY_CAP],*without[QUERY_CAP]; int nwith,nwithout; } system_t;
static system_t systems[SYSTEM_CAP]; static int system_count;
/* A component: its name, and for each field a name and whether it is a
 * float (f), a vector (v), an entity (e) or a string (s). One of the
 * engine's node components (node_components.h) is known without being
 * declared, and is in the list once the script names it. */
#define COMPONENT_CAP 32
#define FIELD_CAP 32
typedef struct { const char *name,*fields[FIELD_CAP]; char layout[FIELD_CAP+1]; int nfields,kept,engine; } component_t;
static component_t components[COMPONENT_CAP+NODE_COMP_COUNT]; static int component_count;
static char engine_names[NODE_COMP_COUNT][FIELD_CAP*32];
static const component_t *find_component(const char *name) {
    for(int k=0;k<component_count;k++) if(!strcmp(components[k].name,name)) return &components[k];
    return NULL;
}
/* The word a field starts at, and its kind. A vector's parts are fields of
 * their own, by QuakeC's spelling: home_x, home_y, home_z. */
static int find_field(const component_t *c,const char *name,int *word,char *kind) {
    int at=0;size_t n=strlen(name);
    for(int k=0;k<c->nfields;k++) {
        if(!strcmp(c->fields[k],name)) {*word=at;*kind=c->layout[k];return 1;}
        if(c->layout[k]=='v'&&n>2&&name[n-2]=='_'&&name[n-1]>='x'&&name[n-1]<='z'&&strlen(c->fields[k])==n-2&&!strncmp(c->fields[k],name,n-2)) {
            *word=at+(name[n-1]-'x');*kind='f';return 1;}
        at+=c->layout[k]=='v'?3:1;
    }
    return 0;
}
/* component NAME { float a; vector b; entity c; }  becomes a global that
 * holds the component's number once the engine has been told of it. */
static int engine_count(void) {int n=0;for(int k=0;k<component_count;k++)n+=components[k].engine;return n;}
/* The engine's node components a script names, anywhere, known before the
 * script's own are read: each is a global declared before the script's code,
 * given its number as the game code is loaded. */
static void add_engine_components(tokens_t *t,FILE *out) {
    for(int d=0;d<NODE_COMP_COUNT;d++) {
        const node_component_def_t *def=&node_component_defs[d];int used=0;
        for(size_t i=0;i<t->count&&!used;i++) used=!strcmp(t->items[i].text,def->name);
        if(!used) continue;
        component_t c={0};c.name=def->name;c.engine=1;
        snprintf(engine_names[d],sizeof(engine_names[d]),"%s",def->fields);
        snprintf(c.layout,sizeof(c.layout),"%s",def->layout);
        for(char *p=strtok(engine_names[d]," ");p&&c.nfields<FIELD_CAP;p=strtok(NULL," ")) c.fields[c.nfields++]=p;
        components[component_count++]=c;
        fprintf(out,"float %s;\n",c.name);
    }
}
static int emit_component(tokens_t *t,size_t *index,FILE *out,int kept) {
    size_t i=*index;int line=t->items[i].line;component_t c={0};c.kept=kept;
    if(component_count-engine_count()==COMPONENT_CAP) {error_at(line,"too many components");return 0;}
    if(i+2>=t->count||!is_ident(t->items[i+1].text)||strcmp(t->items[i+2].text,"{")) {error_at(line,"expected: component Name { fields }");return 0;}
    c.name=t->items[i+1].text;i+=3;
    const component_t *known=find_component(c.name);
    if(known&&known->engine) {error_at(line,"that is one of the engine's node components: use it without declaring it");return 0;}
    if(known) {error_at(line,"two components have the same name");return 0;}
    while(i<t->count&&strcmp(t->items[i].text,"}")) {
        const char *type=t->items[i].text;char kind=!strcmp(type,"float")||!strcmp(type,"bool")?'f':!strcmp(type,"vector")?'v':!strcmp(type,"entity")?'e':!strcmp(type,"string")?'s':0;
        if(!kind) {error_at(t->items[i].line,"a component's fields are float, bool, vector, entity or string");return 0;}
        if(i+2>=t->count||!is_ident(t->items[i+1].text)||strcmp(t->items[i+2].text,";")) {error_at(t->items[i].line,"expected: type name; in a component");return 0;}
        if(c.nfields==FIELD_CAP) {error_at(t->items[i].line,"a component may have at most 32 fields");return 0;}
        int word;char other;
        if(find_field(&c,t->items[i+1].text,&word,&other)) {error_at(t->items[i].line,"two fields of a component have the same name");return 0;}
        c.fields[c.nfields]=t->items[i+1].text;c.layout[c.nfields++]=kind;i+=3;
    }
    if(i>=t->count) {error_at(line,"unterminated component");return 0;}
    fprintf(out,"float %s ; ",c.name);
    components[component_count++]=c;*index=i+1;return 1;
}
/* e->Name.field, where it is read, becomes a call that fetches it; where it
 * is assigned, the whole statement becomes a call that stores it:
 *   e->Name.field = x;    ecs_set_f ( e , Name , 0 , x ) ;
 *   e->Name.field += x;   ecs_set_f ( e , Name , 0 , ecs_get_f ( e , Name , 0 ) + ( x ) ) ;
 * The entity is a single name. Returns 0 for an error, 1 if it wrote the
 * access (a read), 2 if it began an assignment that ends at the statement's
 * semicolon, where *closing parentheses are still owed. */
static int emit_access(tokens_t *t,size_t *index,FILE *out,int *closing) {
    size_t i=*index;int line=t->items[i].line,word;char kind;
    const char *entity=t->items[i].text;
    const component_t *c=i+4<t->count?find_component(t->items[i+2].text):NULL;
    if(!is_ident(entity)||(i&&!strcmp(t->items[i-1].text,"."))) {error_at(line,"the entity before '->' must be a single name");return 0;}
    if(!c||strcmp(t->items[i+3].text,".")) {error_at(line,"expected: entity->Component.field");return 0;}
    if(!find_field(c,t->items[i+4].text,&word,&kind)) {error_at(line,"the component has no such field");return 0;}
    const char *next=i+5<t->count?t->items[i+5].text:"";
    int assign=!strcmp(next,"=")||!strcmp(next,"+=")||!strcmp(next,"-=")||!strcmp(next,"*=")||!strcmp(next,"/=");
    if(!strcmp(next,"++")||!strcmp(next,"--")) {error_at(line,"use += 1 or -= 1 on a component's field");return 0;}
    if(!assign) {fprintf(out,"ecs_get_%c ( %s , %s , %d ) ",kind,entity,c->name,word);*index=i+5;return 1;}
    if(*closing) {error_at(line,"one assignment to a component's field in a statement");return 0;}
    fprintf(out,"ecs_set_%c ( %s , %s , %d , ",kind,entity,c->name,word);
    *closing=1;
    if(strcmp(next,"=")) {fprintf(out,"ecs_get_%c ( %s , %s , %d ) %c ( ",kind,entity,c->name,word,next[0]);*closing=2;}
    *index=i+6;return 2;
}
/* $name is a number the game remembers by name, the same the dialogue files
 * test and change. Where it is read it becomes a call that fetches it; where
 * it is assigned, the whole statement becomes a call that stores it:
 *   $trust             story_get ( "trust" )
 *   $trust = x;        story_set ( "trust" , x ) ;
 *   $trust += x;       story_set ( "trust" , story_get ( "trust" ) + ( x ) ) ;
 * Returns as emit_access does. */
static int emit_story(tokens_t *t,size_t *index,FILE *out,int *closing) {
    size_t i=*index;int line=t->items[i].line;const char *name=t->items[i].text+1;
    const char *next=i+1<t->count?t->items[i+1].text:"";
    int assign=!strcmp(next,"=")||!strcmp(next,"+=")||!strcmp(next,"-=")||!strcmp(next,"*=")||!strcmp(next,"/=");
    if(!strcmp(next,"++")||!strcmp(next,"--")) {error_at(line,"use += 1 or -= 1 on a number the game remembers");return 0;}
    if(!assign) {fprintf(out,"story_get ( \"%s\" ) ",name);*index=i+1;return 1;}
    if(*closing) {error_at(line,"one assignment to a component's field or a remembered number in a statement");return 0;}
    fprintf(out,"story_set ( \"%s\" , ",name);
    *closing=1;
    if(strcmp(next,"=")) {fprintf(out,"story_get ( \"%s\" ) %c ( ",name,next[0]);*closing=2;}
    *index=i+2;return 2;
}
/* on NAME { body }  is what the game does when a dialogue file says '@ NAME',
 * or when a talk begins or ends (dialogue_start, dialogue_end): an ordinary
 * function the engine finds by its name, with the player as self and whom
 * they talk with as other. */
/* persist float name;  persist string name = "x";  A variable that is the same in the next level as it was when this
 * one was left. It is an ordinary global to the code that uses it; the engine is handed its value as a level is left
 * (quiver_persist_save) and hands it back as the game code is loaded for the next (quiver_ecs_register). */
#define PERSIST_CAP 256
typedef struct { const char *name; char kind; } persist_t;
static persist_t persists[PERSIST_CAP]; static int persist_count;
static int emit_persist(tokens_t *t,size_t *index,FILE *out) {
    size_t i=*index;int line=t->items[i].line;
    const char *type=i+1<t->count?t->items[i+1].text:"";
    char kind=!strcmp(type,"float")||!strcmp(type,"bool")?'f':!strcmp(type,"vector")?'v':!strcmp(type,"string")?'s':0;
    if(!kind) {error_at(line,!strcmp(type,"entity")?"an entity does not go to the next level: persist is for a float, bool, vector or string":"expected: persist float, bool, vector or string name; or persist component Name { fields }");return 0;}
    if(i+3>=t->count||!is_ident(t->items[i+2].text)) {error_at(line,"expected: persist type name;");return 0;}
    const char *name=t->items[i+2].text,*after=t->items[i+3].text;
    if(strcmp(after,";")&&strcmp(after,"=")) {error_at(line,"a persist declaration is one variable, then ';' or '=' and what it begins a new game as");return 0;}
    if(strlen(name)>=64) {error_at(line,"a persist variable's name is fewer than 64 characters");return 0;}
    for(int k=0;k<persist_count;k++) if(!strcmp(persists[k].name,name)) {error_at(line,"two persist variables have the same name");return 0;}
    if(persist_count==PERSIST_CAP) {error_at(line,"too many persist variables");return 0;}
    /* `var`: a global with a value to begin with is otherwise a constant to the QuakeC compiler, and is left out of saved games. */
    fprintf(out,"var %s %s ",mapped(type),name);
    for(i+=3;i<t->count&&strcmp(t->items[i].text,";");i++) {
        const char *s=t->items[i].text;
        if(!strcmp(s,"{")||!strcmp(s,",")||!strcmp(s,"(")||s[0]=='$') {error_at(line,"a persist variable begins as a plain value: a number, a vector or a string");return 0;}
        fprintf(out,"%s ",mapped(s));
    }
    if(i==t->count) {error_at(line,"expected ';'");return 0;}
    fputs("; ",out);
    persists[persist_count].name=name;persists[persist_count++].kind=kind;
    *index=i+1;return 1;
}
static int emit_on(tokens_t *t,size_t *index,FILE *out,int *output_line) {
    size_t i=*index;int line=t->items[i].line;
    if(i+2>=t->count||!is_ident(t->items[i+1].text)||strcmp(t->items[i+2].text,"{")) {error_at(line,"expected: on name { what to do }");return 0;}
    fprintf(out,"void ( ) quiver_on_%s = { ",t->items[i+1].text);
    while(*output_line<t->items[i+2].line) {fputc('\n',out);(*output_line)++;}
    *index=i+3;return 1;
}
/* A list of component names divided by commas, up to a token that ends it. */
static int parse_names(tokens_t *t,size_t *i,const char **names,int *count,int line) {
    for(;;) {
        if(*i>=t->count||!is_ident(t->items[*i].text)) {error_at(line,"expected a component name");return 0;}
        if(*count==QUERY_CAP) {error_at(line,"a system may name at most 8 components in each list");return 0;}
        for(int k=0;k<*count;k++) if(!strcmp(names[k],t->items[*i].text)) {error_at(line,"a component is named twice");return 0;}
        names[(*count)++]=t->items[(*i)++].text;
        if(*i<t->count&&!strcmp(t->items[*i].text,",")) {(*i)++;continue;}
        return 1;
    }
}
/* system NAME ( entity E [, float T] ) [with A, B] [without C, D] { body }
 * becomes an ordinary function of an entity and a time. */
static int emit_system(tokens_t *t,size_t *index,FILE *out,int *output_line) {
    size_t i=*index;int line=t->items[i].line;system_t sys={0};
    if(system_count==SYSTEM_CAP) {error_at(line,"too many systems");return 0;}
    if(i+4>=t->count||!is_ident(t->items[i+1].text)||strcmp(t->items[i+2].text,"(")||strcmp(t->items[i+3].text,"entity")||!is_ident(t->items[i+4].text)) {
        error_at(line,"expected: system name(entity e) or system name(entity e, float time)");return 0;}
    sys.name=t->items[i+1].text;const char *entity=t->items[i+4].text,*time_name="quiver_system_time";i+=5;
    for(int k=0;k<system_count;k++) if(!strcmp(systems[k].name,sys.name)) {error_at(line,"two systems have the same name");return 0;}
    if(i+2<t->count&&!strcmp(t->items[i].text,",")) {
        if(strcmp(t->items[i+1].text,"float")||!is_ident(t->items[i+2].text)) {error_at(line,"a system's second parameter is its float time");return 0;}
        time_name=t->items[i+2].text;i+=3;
    }
    if(i>=t->count||strcmp(t->items[i].text,")")) {error_at(line,"a system takes an entity and, optionally, a float time");return 0;}
    i++;
    if(i<t->count&&!strcmp(t->items[i].text,"with")) {i++;if(!parse_names(t,&i,sys.with,&sys.nwith,line))return 0;}
    if(i<t->count&&!strcmp(t->items[i].text,"without")) {i++;if(!parse_names(t,&i,sys.without,&sys.nwithout,line))return 0;}
    for(int a=0;a<sys.nwith;a++)for(int b=0;b<sys.nwithout;b++)if(!strcmp(sys.with[a],sys.without[b])) {error_at(line,"a system asks for a component and refuses the same one");return 0;}
    if(i>=t->count||strcmp(t->items[i].text,"{")) {error_at(line,"expected 'with', 'without' or the system's body");return 0;}
    fprintf(out,"void ( entity %s , float %s ) %s = { ",entity,time_name,sys.name);
    while(*output_line<t->items[i].line) {fputc('\n',out);(*output_line)++;}
    systems[system_count++]=sys;*index=i+1;return 1;
}
static void emit_registration(FILE *out) {
    if(!system_count&&!component_count&&!persist_count)return;
    if(persist_count) {
        /* What the engine calls as a level is left for another. */
        fprintf(out,"\nvoid ( ) quiver_persist_save = { ");
        for(int k=0;k<persist_count;k++) fprintf(out,"persist_put_%c ( \"%s\" , %s ) ; ",persists[k].kind,persists[k].name,persists[k].name);
        fprintf(out,"};");
    }
    fprintf(out,"\nvoid ( ) quiver_ecs_register = { ");
    /* Each variable is what it was when the last level was left, or what it was declared as. */
    for(int k=0;k<persist_count;k++) fprintf(out,"%s = persist_get_%c ( \"%s\" , %s ) ; ",persists[k].name,persists[k].kind,persists[k].name,persists[k].name);
    /* Components first: a system may ask for one. */
    for(int pass=0;pass<2;pass++) for(int k=0;k<component_count;k++) {
        if(components[k].engine!=pass) continue;
        fprintf(out,"%s = ecs_component ( \"%s\" , \"%s\" , \"",components[k].name,components[k].name,components[k].layout);
        for(int f=0;f<components[k].nfields;f++) fprintf(out,"%s%s",f?" ":"",components[k].fields[f]);
        fprintf(out,"\" ) ; ");
        if(components[k].kept) fprintf(out,"persist_component ( %s ) ; ",components[k].name);
    }
    for(int k=0;k<system_count;k++) {
        fprintf(out,"ecs_system ( \"%s\" , %s , \"",systems[k].name,systems[k].name);
        for(int a=0;a<systems[k].nwith;a++)fprintf(out,"%s%s",a?" ":"",systems[k].with[a]);
        fprintf(out,"\" , \"");
        for(int a=0;a<systems[k].nwithout;a++)fprintf(out,"%s%s",a?" ":"",systems[k].without[a]);
        fprintf(out,"\" ) ; ");
    }
    fprintf(out,"};\n");
}
static int emit(tokens_t *t,FILE *out) {
    size_t i=0;int depth=0, output_line=1;
    system_count=component_count=persist_count=0;
    int closing=0,paren=0; /* an assignment to a component's field being written, and the parentheses open inside it */
    fprintf(out,"/* Generated by QuiverScript; semantic checks are performed by FTEQCC. */\nfloat(float x) sin = #60;\nfloat(float x) sqrt = #62;\n"
        "void(string name, void(entity e, float t) fn, string with, string without) ecs_system = #0;\n"
        "float(string name, string layout, string fields) ecs_component = #0;\n"
        "void(entity e, float component) ecs_add = #0;\nvoid(entity e, float component) ecs_remove = #0;\nfloat(entity e, float component) ecs_has = #0;\n"
        "float(entity e, float component, float word) ecs_get_f = #0;\nentity(entity e, float component, float word) ecs_get_e = #0;\n"
        "vector(entity e, float component, float word) ecs_get_v = #0;\n"
        "void(entity e, float component, float word, float value) ecs_set_f = #0;\nvoid(entity e, float component, float word, entity value) ecs_set_e = #0;\n"
        "void(entity e, float component, float word, vector value) ecs_set_v = #0;\n"
        "string(entity e, float component, float word) ecs_get_s = #0;\nvoid(entity e, float component, float word, string value) ecs_set_s = #0;\n"
        "float(entity player, entity with, string file, string node) dialogue_start = #0;\nfloat(entity player) dialogue_active = #0;\n"
        "void(entity player) dialogue_end = #0;\nfloat(string name) story_get = #0;\nvoid(string name, float value) story_set = #0;\n"
        "float(string name, float otherwise) persist_get_f = #0;\nvector(string name, vector otherwise) persist_get_v = #0;\n"
        "string(string name, string otherwise) persist_get_s = #0;\nvoid(string name, float value) persist_put_f = #0;\n"
        "void(string name, vector value) persist_put_v = #0;\nvoid(string name, string value) persist_put_s = #0;\n"
        "void(float component) persist_component = #0;\n"
        "float(entity e, string names) character_tell = #0;\nstring(entity e) character_name = #0;\n"
        "float(string sample) lipsync_length = #0;\n"
        "float(entity e, string clip, float blend) anim_play = #0;\nvoid(entity e, float blend) anim_stop = #0;\n"
        "float(entity e, string clip, string mask, float weight) anim_layer = #0;\nfloat(string clip) anim_length = #0;\n"
        "float(entity e, string graph) animgraph_set = #0;\nfloat(entity e, string name, float value) animgraph_param = #0;\n"
        "float(entity e, string name, vector value) animgraph_paramv = #0;\nfloat(entity e, string name, string id) animgraph_paramid = #0;\n"
        "float(entity e, string name) animgraph_get = #0;\nstring(entity e, string machine) animgraph_state = #0;\n"
        "vector(entity e) animgraph_rootmotion = #0;\n");
    if (!source_name || strpbrk(source_name, "()\r\n")) { error_at(1,"source filename contains unsupported characters"); return 0; }
    add_engine_components(t,out);
    fprintf(out,"#pragma file(%s)\n#pragma line(1)\n",source_name);
    while(i<t->count) {
        const char *s=t->items[i].text;int line=t->items[i].line;
        while(output_line<line) {fputc('\n',out);output_line++;}
        if (!strcmp(s,"struct") || !strcmp(s,"class") || !strcmp(s,"switch") ||
            !strcmp(s,"case") || !strcmp(s,"[") || !strcmp(s,"]")) {
            error_at(line,"unsupported QuiverScript construct"); return 0;
        }
        if(depth==0 && !strcmp(s,"system")) {if(!emit_system(t,&i,out,&output_line))return 0;depth=1;continue;}
        if(depth==0 && !strcmp(s,"component")) {if(!emit_component(t,&i,out,0))return 0;continue;}
        if(depth==0 && !strcmp(s,"persist")) {
            if(i+1<t->count && !strcmp(t->items[i+1].text,"component")) {i++;if(!emit_component(t,&i,out,1))return 0;}
            else if(!emit_persist(t,&i,out)) return 0;
            continue;
        }
        if(depth==0 && !strcmp(s,"on") && i+1<t->count && is_ident(t->items[i+1].text) && !is_type(s)) {if(!emit_on(t,&i,out,&output_line))return 0;depth=1;continue;}
        if(s[0]=='$') {
            if(depth==0) {error_at(line,"a number the game remembers is used inside a function");return 0;}
            int did=emit_story(t,&i,out,&closing);if(!did)return 0;if(did==2)paren=0;continue;
        }
        if(depth>0 && i+1<t->count && !strcmp(t->items[i+1].text,"->")) {int did=emit_access(t,&i,out,&closing);if(!did)return 0;if(did==2)paren=0;continue;}
        if(!strcmp(s,"->")) {error_at(line,"the entity before '->' must be a single name");return 0;}
        if(closing) {
            /* The value assigned runs to the semicolon that ends the statement. */
            if(!strcmp(s,"(")) paren++;
            else if(!strcmp(s,")")) {if(!paren){error_at(line,"an assignment to a component's field is a statement of its own");return 0;}paren--;}
            else if(!strcmp(s,"{")||!strcmp(s,"}")) {error_at(line,"expected ';' after an assignment to a component's field");return 0;}
            else if(!strcmp(s,";")&&!paren) {fprintf(out,closing==2?") ) ; ":") ; ");closing=0;i++;continue;}
        }
        if(depth==0 && is_type(s) && i+2<t->count && is_ident(t->items[i+1].text) && !strcmp(t->items[i+2].text,"(")) {
            const char *type=mapped(s),*name=t->items[i+1].text;size_t j=i+3;int paren=1;
            while(j<t->count&&paren) {if(!strcmp(t->items[j].text,"("))paren++;else if(!strcmp(t->items[j].text,")"))paren--;j++;}
            if(paren||j>=t->count||strcmp(t->items[j].text,"{")) {error_at(line,"expected a function body after parameter list");return 0;}
            fprintf(out,"%s ( ",type);
            for(size_t k=i+3;k+1<j;k++)fprintf(out,"%s ",mapped(t->items[k].text));
            fprintf(out,") %s = { ",name);
            while(output_line<t->items[j].line) {fputc('\n',out);output_line++;}
            depth=1;i=j+1;continue;
        }
        if(!strcmp(s,"{"))depth++;
        if(!strcmp(s,"}")) {if(!depth){error_at(line,"unexpected '}'");return 0;}depth--;fprintf(out,depth?"} ":"}; ");i++;continue;}
        if(depth==0 && !is_type(s)) {error_at(line,"expected a typed function or global declaration");return 0;}
        if(depth==0) {
            /* Emit module-level declaration through its terminating semicolon. One with a value to begin with is
             * marked `var`: to the QuakeC compiler it is otherwise a constant, which a saved game leaves out, and
             * a script that had changed it would find it back at its first value after a load. */
            for(size_t j=i;j<t->count&&strcmp(t->items[j].text,";");j++) if(!strcmp(t->items[j].text,"=")) {fputs("var ",out);break;}
            while(i<t->count&&strcmp(t->items[i].text,";")) {if(!strcmp(t->items[i].text,"{")){error_at(line,"invalid global declaration");return 0;}
                if(t->items[i].text[0]=='$'){error_at(line,"a number the game remembers is used inside a function");return 0;}
                fprintf(out,"%s ",mapped(t->items[i++].text));}
            if(i==t->count){error_at(line,"expected ';'");return 0;}fputs("; ",out);i++;continue;
        }
        fprintf(out,"%s ",mapped(s));i++;
    }
    if(depth){error_at(t->count?t->items[t->count-1].line:1,"unterminated function body");return 0;}
    emit_registration(out);
    return !ferror(out);
}
static int transpile(const char *input,const char *output) {
    source_name=input;char *src=read_file(input);tokens_t tokens={0};FILE *out=NULL;int ok=0;
    if(!src)return 0;
    if(!tokenize(src,&tokens))goto done;
    out=fopen(output,"wb");if(!out){fprintf(stderr,"Cannot write %s: %s\n",output,strerror(errno));goto done;}
    ok=emit(&tokens,out);if(fclose(out))ok=0;out=NULL;
    if(!ok)remove(output);
 done:if(out)fclose(out);free(src);free_tokens(&tokens);return ok;
}
/* The compiler's optimisations are off but for four that it has on by
 * default itself and that leave fewer instructions to run: an assignment in
 * one instruction rather than two, if (!x) in one, a float parameter stored
 * as one float rather than a vector, and arithmetic on constants done now.
 * The others shrink the file by stripping names a debugger or an error
 * message wants. */
#define QCC_FLAGS "-O0","-Ot","-Oi","-Op","-Oa"
static int run_qcc(const char *qcc,const char *src) {
#ifdef _WIN32
    char cwd[PATH_CAP]; if (!_getcwd(cwd,sizeof(cwd)) || _chdir(src)) return 0;
    const char *args[]={qcc,QCC_FLAGS,NULL}; intptr_t status=_spawnv(_P_WAIT,qcc,args); _chdir(cwd); return status==0;
#else
    pid_t child=fork();if(child<0){perror("fork");return 0;}if(!child){if(chdir(src)){perror(src);_exit(127);}execl(qcc,qcc,QCC_FLAGS,(char*)NULL);perror(qcc);_exit(127);}
    int status;while(waitpid(child,&status,0)<0)if(errno!=EINTR){perror("waitpid");return 0;}return WIFEXITED(status)&&WEXITSTATUS(status)==0;
#endif
}
static int build(const char *script,const char *game,const char *qcc,const char *source) {
    char work[PATH_CAP],qc[PATH_CAP],path[PATH_CAP],dest[PATH_CAP],generated[PATH_CAP],built[PATH_CAP],final[PATH_CAP],qcc_path[PATH_CAP];
    if (!absolute_path(qcc_path,qcc)) {fprintf(stderr,"Invalid compiler path: %s\n",qcc);return 0;}
    if(!path_join(work,game,"quiverscript")||!path_join(qc,work,"qc")||!make_dir(game)||!make_dir(work)||!make_dir(qc))return 0;
    if(!path_join(path,source,"progs.src"))return 0;
    char *manifest=read_file(path);if(!manifest)return 0;
    if(!path_join(dest,qc,"progs.src")){free(manifest);return 0;}
    FILE *out=fopen(dest,"wb");if(!out){free(manifest);return 0;}fprintf(out,"../progs.dat\n");
    char *line=strtok(manifest,"\n\r"); /* skip original output path */
    while((line=strtok(NULL,"\n\r"))) {
        while(isspace((unsigned char)*line))line++;
        if(!*line || (*line=='/'&&line[1]=='/'))continue;
        char name[256];size_t n=0;while(line[n]&&!isspace((unsigned char)line[n])&&n<sizeof(name)-1){name[n]=line[n];n++;}name[n]=0;
        if(!n||strstr(name,"..")||strchr(name,'/')||strchr(name,'\\')||!path_join(path,source,name)||!path_join(dest,qc,name)||!copy_file(path,dest)){fclose(out);free(manifest);return 0;}
        fprintf(out,"%s\n",name);
    }
    free(manifest);fprintf(out,"quiverscript_generated.qc\n");if(fclose(out))return 0;
    if(!path_join(generated,qc,"quiverscript_generated.qc")||!transpile(script,generated))return 0;
    if(!path_join(dest,work,"generated.qc")||!copy_file(generated,dest))return 0;
    if(!run_qcc(qcc_path,qc)){fprintf(stderr,"QuakeC compilation failed; package was not updated\n");return 0;}
    if(!path_join(built,work,"progs.dat")||!path_join(final,game,"progs.dat.tmp")||!copy_file(built,final))return 0;
    if(!path_join(dest,game,"progs.dat"))return 0;
#ifdef _WIN32
    if(!MoveFileExA(final,dest,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        fprintf(stderr,"Cannot install %s: Windows error %lu\n",dest,(unsigned long)GetLastError());return 0;
    }
#else
    if(rename(final,dest)){fprintf(stderr,"Cannot install %s: %s\n",dest,strerror(errno));return 0;}
#endif
    printf("QuiverScript package built: %s\n",dest);return 1;
}
int main(int argc,char **argv) {
    if(argc==4&&!strcmp(argv[1],"transpile"))return transpile(argv[2],argv[3])?0:1;
    if(argc==10&&!strcmp(argv[1],"build")) {
        const char *script=NULL,*game=NULL,*qcc=NULL,*source=NULL;
        for(int i=2;i+1<argc;i+=2) {
            if(!strcmp(argv[i],"--script"))script=argv[i+1];else if(!strcmp(argv[i],"--game-dir"))game=argv[i+1];
            else if(!strcmp(argv[i],"--qcc"))qcc=argv[i+1];else if(!strcmp(argv[i],"--qc-source"))source=argv[i+1];else break;
        }
        if(script&&game&&qcc&&source)return build(script,game,qcc,source)?0:1;
    }
    fprintf(stderr,"Usage: quiverscript transpile INPUT.qs OUTPUT.qc\n       quiverscript build --script INPUT.qs --game-dir DIR --qcc FTEQCC --qc-source ID1_SOURCES\n");return 2;
}
