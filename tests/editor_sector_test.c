/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "editor_sector.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void assert_brush_planes_usable(const editor_map_t *map);

static void expect_box(editor_sector_map_t *m,const double lo[3],const double hi[3])
{
    char error[256]={0};if(!EditorSector_AddBox(m,lo,hi,"stone1",NULL,error,sizeof(error))){fprintf(stderr,"AddBox: %s\n",error);abort();}
}
static void expect_overlap_rejected(editor_sector_map_t *m,const double lo[3],const double hi[3])
{
    char error[256]={0};size_t count=m->num_sectors;
    assert(!EditorSector_AddBox(m,lo,hi,"stone1",NULL,error,sizeof(error)));
    assert(strstr(error,"overlap"));assert(m->num_sectors==count);
}
static size_t vertex_at(const editor_sector_map_t *m,double x,double y,double z)
{
    for(size_t i=0;i<m->num_vertices;++i){const double *p=m->vertices[i].position;if(p[0]==x&&p[1]==y&&p[2]==z)return i;}
    abort();
}
/* Simulate a saved document whose adjoining sectors independently own a
 * geometrically identical corner rather than sharing one global index. */
static size_t duplicate_sector_vertex(editor_sector_map_t *m,size_t sector,size_t vertex)
{
    size_t id=m->num_vertices;void *grown=realloc(m->vertices,(id+1)*sizeof(*m->vertices));assert(grown);
    m->vertices=grown;m->vertices[id]=m->vertices[vertex];++m->num_vertices;size_t replaced=0;
    for(size_t f=0;f<m->sectors[sector].num_faces;++f)for(size_t i=0;i<m->sectors[sector].faces[f].num_vertices;++i)
        if(m->sectors[sector].faces[f].vertices[i]==vertex){m->sectors[sector].faces[f].vertices[i]=id;++replaced;}
    assert(replaced>=3);return id;
}
static void test_sector_props(void)
{
    char error[256]={0};editor_sector_map_t m={0},loaded={0};char *text=NULL;size_t length=0;
    const double lo[]={-128,-128,0},hi[]={128,128,128},plo[]={-128,-128,0},phi[]={-64,-64,64};
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    expect_overlap_rejected(&m,plo,phi);
    for(int type=EDITOR_SECTOR_PROP_STATIC;type<=EDITOR_SECTOR_PROP_MOVABLE;++type)
        assert(EditorSector_AddBoxOfType(&m,plo,phi,"stone1",(editor_sector_prop_type_t)type,NULL,error,sizeof(error)));
    const double velocity[]={1.25,-2.5,3.75},invalid[]={NAN,0,0};
    assert(!EditorSector_SetPropVelocity(&m,1,velocity,error,sizeof(error)));
    assert(!EditorSector_SetPropVelocity(&m,2,invalid,error,sizeof(error)));
    assert(EditorSector_SetPropVelocity(&m,2,velocity,error,sizeof(error)));
    assert(EditorSector_SetPropVelocity(&m,3,velocity,error,sizeof(error)));
    size_t world=m.sectors[0].faces[0].vertices[0],prop=m.sectors[2].faces[0].vertices[0];
    assert(world!=prop&&!EditorSector_VerticesEditTogether(&m,0,world,2,prop));
    double original[3];memcpy(original,m.vertices[world].position,sizeof(original));
    double moved[3]={m.vertices[prop].position[0]+8,m.vertices[prop].position[1],m.vertices[prop].position[2]};
    assert(EditorSector_SetVertex(&m,prop,moved,error,sizeof(error)));
    assert(!memcmp(original,m.vertices[world].position,sizeof(original)));
    assert(m.sectors[2].prop_type==EDITOR_SECTOR_PROP_DYNAMIC&&!memcmp(m.sectors[2].prop_velocity,velocity,sizeof velocity));
    assert(EditorSector_Serialize(&m,&text,&length)&&strstr(text,"SECTOR_PROPS\n"));
    assert(EditorSector_Parse(&loaded,text,length,error,sizeof(error)));free(text);
    assert(loaded.num_sectors==4);
    for(int type=EDITOR_SECTOR_PROP_STATIC;type<=EDITOR_SECTOR_PROP_MOVABLE;++type)assert(loaded.sectors[type].prop_type==(editor_sector_prop_type_t)type);
    assert(!memcmp(loaded.sectors[2].prop_velocity,velocity,sizeof velocity));
    assert(!EditorSector_SetPropType(&loaded,2,EDITOR_SECTOR_WORLD,error,sizeof(error)));
    assert(loaded.sectors[2].prop_type==EDITOR_SECTOR_PROP_DYNAMIC);
    assert(EditorSector_SetPropType(&loaded,2,EDITOR_SECTOR_PROP_STATIC,error,sizeof(error)));
    assert(EditorSector_SetPropType(&loaded,2,EDITOR_SECTOR_PROP_DYNAMIC,error,sizeof(error)));
    assert(!memcmp(loaded.sectors[2].prop_velocity,velocity,sizeof velocity));
    EditorSector_Free(&loaded);EditorSector_Free(&m);

    /* Converting an adjoining room into an independent prop detaches its
     * shared indices. A portal-connected room cannot be converted. */
    const double a[]={0,0,0},b[]={128,128,128},c[]={128,0,0},d[]={256,128,128};
    assert(EditorSector_Init(&m));expect_box(&m,a,b);expect_box(&m,c,d);
    size_t shared=vertex_at(&m,128,0,0);
    assert(EditorSector_SetPropType(&m,1,EDITOR_SECTOR_PROP_DYNAMIC,error,sizeof(error)));
    size_t detached=SIZE_MAX;
    for(size_t f=0;f<m.sectors[1].num_faces;++f)for(size_t i=0;i<m.sectors[1].faces[f].num_vertices;++i){
        size_t v=m.sectors[1].faces[f].vertices[i];if(!memcmp(m.vertices[v].position,m.vertices[shared].position,sizeof m.vertices[v].position))detached=v;}
    assert(detached!=SIZE_MAX&&detached!=shared);
    double newpoint[]={144,0,0};assert(EditorSector_SetVertex(&m,detached,newpoint,error,sizeof(error)));
    assert(m.vertices[shared].position[0]==128&&m.sectors[1].prop_type==EDITOR_SECTOR_PROP_DYNAMIC);
    assert(!EditorSector_MergeVertices(&m,detached,shared,error,sizeof(error)));
    EditorSector_Free(&m);
    assert(EditorSector_Init(&m));expect_box(&m,a,b);expect_box(&m,c,d);
    assert(EditorSector_LinkPortal(&m,0,1,1,0,error,sizeof(error)));
    assert(!EditorSector_SetPropType(&m,1,EDITOR_SECTOR_PROP_STATIC,error,sizeof(error)));
    assert(m.sectors[1].prop_type==EDITOR_SECTOR_WORLD&&EditorSector_Validate(&m,error,sizeof(error)));
    EditorSector_Free(&m);
}
static void test_duplicate_prop(void)
{
    editor_sector_map_t m={0},loaded={0};char error[256]={0},*text=NULL,*after=NULL;size_t length=0,n=0,copy=SIZE_MAX;
    const double lo[]={0,0,0},hi[]={512,512,256},plo[]={32,32,32},phi[]={96,96,96};
    const double velocity[]={2,-3,4},offset[]={128,0,0};
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    assert(EditorSector_AddBoxOfType(&m,plo,phi,"stone1",EDITOR_SECTOR_PROP_DYNAMIC,NULL,error,sizeof error));
    assert(EditorSector_SetPropVelocity(&m,1,velocity,error,sizeof error));
    assert(EditorSector_SetFaceMaterial(&m,1,0,"stone2",error,sizeof(error)));
    assert(EditorSector_DuplicateProp(&m,1,offset,&copy,error,sizeof error)&&copy==2);
    assert(m.sectors[copy].prop_type==EDITOR_SECTOR_PROP_DYNAMIC);
    assert(!memcmp(m.sectors[copy].prop_velocity,velocity,sizeof velocity));
    assert(m.sectors[1].num_faces==m.sectors[copy].num_faces);
    for(size_t f=0;f<m.sectors[1].num_faces;++f){const editor_sector_face_t *a=&m.sectors[1].faces[f],*b=&m.sectors[copy].faces[f];
        assert(a->num_vertices==b->num_vertices&&!strcmp(a->material,b->material));
        for(size_t i=0;i<a->num_vertices;++i){size_t av=a->vertices[i],bv=b->vertices[i];assert(av!=bv);
            for(int k=0;k<3;++k)assert(m.vertices[bv].position[k]==m.vertices[av].position[k]+offset[k]);}}
    assert(EditorSector_Serialize(&m,&text,&length));
    const double bad[]={NAN,0,0},far[]={EDITOR_SECTOR_COORD_LIMIT,0,0};
    assert(!EditorSector_DuplicateProp(&m,0,offset,NULL,error,sizeof error));
    assert(!EditorSector_DuplicateProp(&m,1,bad,NULL,error,sizeof error));
    assert(!EditorSector_DuplicateProp(&m,1,far,NULL,error,sizeof error));
    assert(EditorSector_Serialize(&m,&after,&n)&&n==length&&!memcmp(text,after,n));free(after);
    assert(EditorSector_Parse(&loaded,text,length,error,sizeof error));free(text);
    assert(loaded.sectors[copy].prop_type==EDITOR_SECTOR_PROP_DYNAMIC);
    assert(!memcmp(loaded.sectors[copy].prop_velocity,velocity,sizeof velocity));
    assert(!strcmp(loaded.sectors[copy].faces[0].material,"stone2"));
    size_t source=loaded.sectors[1].faces[0].vertices[0],moved=loaded.sectors[copy].faces[0].vertices[0];
    double before[3],target[3];memcpy(before,loaded.vertices[source].position,sizeof before);
    memcpy(target,loaded.vertices[moved].position,sizeof target);target[0]+=8;
    assert(EditorSector_SetVertex(&loaded,moved,target,error,sizeof error));
    assert(!memcmp(before,loaded.vertices[source].position,sizeof before));
    EditorSector_Free(&loaded);EditorSector_Free(&m);
}
static void test_static_collision(void)
{
    editor_sector_map_t m={0},loaded={0},clone={0};char error[256]={0},*text=NULL;size_t n=0,copy;
    const double lo[]={0,0,0},hi[]={512,512,256},plo[]={32,32,32},phi[]={96,96,96};
    const double inside[]={64,64,64},offset[]={128,0,0};bool open,has;
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    assert(EditorSector_AddBoxOfType(&m,plo,phi,"stone1",EDITOR_SECTOR_PROP_STATIC,NULL,error,sizeof error));
    assert(!m.sectors[1].prop_no_collision);
    assert(EditorSector_QueryPointInOpenWorld(&m,inside,&open,&has,error,sizeof error)&&has&&!open);
    assert(EditorSector_Serialize(&m,&text,&n)&&!strstr(text,"SECTOR_COLLISION"));
    assert(EditorSector_Parse(&loaded,text,n,error,sizeof error)&&!loaded.sectors[1].prop_no_collision);free(text);EditorSector_Free(&loaded);
    assert(!EditorSector_SetPropCollisionEnabled(&m,0,false,error,sizeof error));
    assert(EditorSector_SetPropCollisionEnabled(&m,1,false,error,sizeof error));
    assert(EditorSector_QueryPointInOpenWorld(&m,inside,&open,&has,error,sizeof error)&&has&&open);
    assert(EditorSector_Clone(&clone,&m)&&clone.sectors[1].prop_no_collision);EditorSector_Free(&clone);
    assert(EditorSector_DuplicateProp(&m,1,offset,&copy,error,sizeof error)&&m.sectors[copy].prop_no_collision);
    assert(EditorSector_Serialize(&m,&text,&n)&&strstr(text,"SECTOR_COLLISION\n1\n0\n0\n"));
    assert(EditorSector_Parse(&loaded,text,n,error,sizeof error)&&loaded.sectors[1].prop_no_collision&&loaded.sectors[copy].prop_no_collision);free(text);
    assert(EditorSector_SetPropCollisionEnabled(&loaded,1,true,error,sizeof error));
    assert(EditorSector_QueryPointInOpenWorld(&loaded,inside,&open,&has,error,sizeof error)&&!open);
    assert(EditorSector_SetPropType(&loaded,copy,EDITOR_SECTOR_PROP_DYNAMIC,error,sizeof error)&&!loaded.sectors[copy].prop_no_collision);
    EditorSector_Free(&loaded);EditorSector_Free(&m);
}
static void test_coincident_vertex_edit(void)
{
    editor_sector_map_t m={0},loaded={0};char error[256]={0},*before=NULL,*after=NULL;size_t n=0,k=0;
    const double a[]={0,0,0},b[]={128,128,128},c[]={128,0,0},d[]={256,128,128};
    const double e[]={128.0001,-128,0},f[]={256,0,128};
    assert(EditorSector_Init(&m));expect_box(&m,a,b);expect_box(&m,c,d);expect_box(&m,e,f);
    size_t source=vertex_at(&m,128,0,128),duplicate=duplicate_sector_vertex(&m,1,source);
    size_t nearby=vertex_at(&m,128.0001,0,128);assert(EditorSector_Validate(&m,error,sizeof(error)));
    /* No-op edits must not triangulate a face or modify the document. */
    assert(EditorSector_Serialize(&m,&before,&n));double original[]={128,0,128};
    assert(EditorSector_SetVertex(&m,source,original,error,sizeof(error)));
    assert(EditorSector_Serialize(&m,&after,&k)&&n==k&&!memcmp(before,after,n));free(before);free(after);
    double moved[]={128,0,144};
    if(!EditorSector_SetVertex(&m,source,moved,error,sizeof(error))){fprintf(stderr,"coincident move: %s\n",error);abort();}
    assert(m.vertices[source].position[2]==144&&m.vertices[duplicate].position[2]==144);
    assert(m.vertices[nearby].position[0]==128.0001&&m.vertices[nearby].position[2]==128);
    assert(EditorSector_Validate(&m,error,sizeof(error)));
    assert(EditorSector_Serialize(&m,&before,&n)&&EditorSector_Parse(&loaded,before,n,error,sizeof(error)));free(before);
    assert(loaded.vertices[source].position[2]==144&&loaded.vertices[duplicate].position[2]==144);
    /* An invalid move is all-or-nothing, including every coincident alias. */
    assert(EditorSector_Serialize(&loaded,&before,&n));double invalid[]={256,128,128};
    assert(!EditorSector_SetVertex(&loaded,source,invalid,error,sizeof(error)));
    assert(EditorSector_Serialize(&loaded,&after,&k)&&n==k&&!memcmp(before,after,n));free(before);free(after);
    EditorSector_Free(&loaded);EditorSector_Free(&m);

    /* Snapping a shared corner to another vertex moves and merges every
     * coincident alias, even in an unlinked, independently indexed room. */
    const double g[]={0,128,128},h[]={128,256,256},i[]={144,128,128},j[]={272,256,256};
    assert(EditorSector_Init(&m));expect_box(&m,a,b);expect_box(&m,g,h);expect_box(&m,i,j);
    source=vertex_at(&m,128,128,128);duplicate=duplicate_sector_vertex(&m,1,source);
    size_t target=vertex_at(&m,144,128,128);
    assert(EditorSector_Serialize(&m,&before,&n));size_t invalid_target=vertex_at(&m,0,0,0);
    assert(!EditorSector_MergeVertices(&m,source,invalid_target,error,sizeof(error)));
    assert(EditorSector_Serialize(&m,&after,&k)&&n==k&&!memcmp(before,after,n));free(before);free(after);
    if(!EditorSector_MergeVertices(&m,source,target,error,sizeof(error))){fprintf(stderr,"coincident merge: %s\n",error);abort();}
    for(size_t s=0;s<3;++s){size_t references=0;
        for(size_t face=0;face<m.sectors[s].num_faces;++face)for(size_t v=0;v<m.sectors[s].faces[face].num_vertices;++v)
            references+=m.sectors[s].faces[face].vertices[v]==target;
        assert(references>=3);}
    (void)duplicate;assert(EditorSector_Validate(&m,error,sizeof(error)));EditorSector_Free(&m);

    /* Aliases at a junction between two linked portals all follow the edit.
     * Portal-only maintenance must not weld an unlinked coincident room. */
    const double chain_lo[]={128,128,0},chain_hi[]={256,256,128};
    assert(EditorSector_Init(&m));expect_box(&m,a,b);expect_box(&m,c,d);expect_box(&m,chain_lo,chain_hi);
    assert(EditorSector_LinkPortal(&m,0,1,1,0,error,sizeof(error)));
    assert(EditorSector_LinkPortal(&m,1,3,2,2,error,sizeof(error)));
    source=vertex_at(&m,128,128,128);size_t mid=duplicate_sector_vertex(&m,1,source),last=duplicate_sector_vertex(&m,2,source);
    assert(EditorSector_Validate(&m,error,sizeof(error)));double chain_moved[]={128,128,144};
    if(!EditorSector_SetVertex(&m,source,chain_moved,error,sizeof(error))){fprintf(stderr,"portal junction move: %s\n",error);abort();}
    assert(m.vertices[source].position[2]==144&&m.vertices[mid].position[2]==144&&m.vertices[last].position[2]==144);
    assert(EditorSector_Validate(&m,error,sizeof(error)));EditorSector_Free(&m);

    const double unlinked_lo[]={128,128,128},unlinked_hi[]={256,256,256};
    assert(EditorSector_Init(&m));expect_box(&m,a,b);expect_box(&m,c,d);expect_box(&m,unlinked_lo,unlinked_hi);
    assert(EditorSector_LinkPortal(&m,0,1,1,0,error,sizeof(error)));
    source=vertex_at(&m,128,128,128);mid=duplicate_sector_vertex(&m,1,source);last=duplicate_sector_vertex(&m,2,source);
    assert(EditorSector_MergePortalVertices(&m,mid,source,error,sizeof(error)));
    size_t unlinked_references=0;
    for(size_t face=0;face<m.sectors[2].num_faces;++face)for(size_t v=0;v<m.sectors[2].faces[face].num_vertices;++v)
        unlinked_references+=m.sectors[2].faces[face].vertices[v]==last;
    assert(unlinked_references>=3&&EditorSector_Validate(&m,error,sizeof(error)));EditorSector_Free(&m);
}
static void test_merge_vertices(void)
{
    char error[256]={0};editor_sector_map_t m={0};assert(EditorSector_Init(&m));
    const double a[]={0,0,0},b[]={128,128,128},c[]={144,128,128},d[]={272,256,256};
    expect_box(&m,a,b);expect_box(&m,c,d);
    size_t source=vertex_at(&m,128,128,128),target=vertex_at(&m,144,128,128);
    assert(EditorSector_MergeVertices(&m,source,target,error,sizeof(error)));
    size_t references[2]={0,0};for(size_t s=0;s<2;++s)for(size_t f=0;f<m.sectors[s].num_faces;++f)
        for(size_t v=0;v<m.sectors[s].faces[f].num_vertices;++v)references[s]+=m.sectors[s].faces[f].vertices[v]==target;
    assert(references[0]>=3&&references[1]>=3);
    char *before=NULL,*after=NULL;size_t n=0,k=0;assert(EditorSector_Serialize(&m,&before,&n));
    assert(!EditorSector_MergeVertices(&m,target,m.num_vertices,error,sizeof(error)));
    assert(EditorSector_Serialize(&m,&after,&k)&&n==k&&!memcmp(before,after,n));free(before);free(after);
    EditorSector_Free(&m);
    /* Collapsing an edge removes its degenerate triangles only when the
       resulting solid still validates as a closed manifold. */
    assert(EditorSector_Init(&m));expect_box(&m,a,b);
    source=vertex_at(&m,0,0,0);target=vertex_at(&m,128,0,0);
    assert(EditorSector_MergeVertices(&m,source,target,error,sizeof(error)));
    assert(EditorSector_Validate(&m,error,sizeof(error)));EditorSector_Free(&m);
    /* Joining opposite corners pinches the shell into disconnected fans. */
    assert(EditorSector_Init(&m));expect_box(&m,a,b);
    source=vertex_at(&m,0,0,0);target=vertex_at(&m,128,128,128);
    assert(EditorSector_Serialize(&m,&before,&n));
    assert(!EditorSector_MergeVertices(&m,source,target,error,sizeof(error))&&strstr(error,"non-manifold"));
    assert(EditorSector_Serialize(&m,&after,&k)&&n==k&&!memcmp(before,after,n));free(before);free(after);
    EditorSector_Free(&m);
    /* Old documents can contain separate indices on the two sides of a
       portal; welding them preserves the portal and later shared edits. */
    assert(EditorSector_Init(&m));const double e[]={128,0,0},f[]={256,128,128};expect_box(&m,a,b);expect_box(&m,e,f);
    assert(EditorSector_LinkPortal(&m,0,1,1,0,error,sizeof(error)));
    target=vertex_at(&m,128,0,0);source=m.num_vertices;
    void *vertices=realloc(m.vertices,(m.num_vertices+1)*sizeof(*m.vertices));assert(vertices);m.vertices=vertices;
    m.vertices[m.num_vertices++]=m.vertices[target];
    for(size_t j=0;j<m.sectors[1].num_faces;++j)for(size_t v=0;v<m.sectors[1].faces[j].num_vertices;++v)
        if(m.sectors[1].faces[j].vertices[v]==target)m.sectors[1].faces[j].vertices[v]=source;
    assert(EditorSector_Validate(&m,error,sizeof(error)));
    assert(EditorSector_MergeVertices(&m,source,target,error,sizeof(error)));
    assert(EditorSector_Validate(&m,error,sizeof(error)));
    double moved[]={128,0,16};assert(EditorSector_SetVertex(&m,target,moved,error,sizeof(error)));
    assert(EditorSector_Validate(&m,error,sizeof(error)));EditorSector_Free(&m);
}
static void test_multi_merge_vertices(void)
{
    char error[256]={0};editor_sector_map_t m={0};const double lo[]={0,0,0},hi[]={128,128,128};
    /* Two adjacent corners of the floor weld at their midpoint. */
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    size_t a=vertex_at(&m,0,0,0),b=vertex_at(&m,128,0,0),ids[3]={a,b,b};
    if(!EditorSector_MergeVerticesBest(&m,ids,3,error,sizeof(error))){fprintf(stderr,"multi merge: %s\n",error);abort();}
    assert(m.vertices[a].position[0]==64&&m.vertices[a].position[1]==0&&m.vertices[a].position[2]==0);
    assert(EditorSector_Validate(&m,error,sizeof(error)));EditorSector_Free(&m);
    /* Opposite corners pinch the shell, so no candidate works and nothing changes. */
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    a=vertex_at(&m,0,0,0);b=vertex_at(&m,128,128,128);ids[0]=a;ids[1]=b;ids[2]=b;
    char *before=NULL,*after=NULL;size_t n=0,k=0;assert(EditorSector_Serialize(&m,&before,&n));
    assert(!EditorSector_MergeVerticesBest(&m,ids,2,error,sizeof(error))&&*error);
    assert(EditorSector_Serialize(&m,&after,&k)&&n==k&&!memcmp(before,after,n));free(before);free(after);
    EditorSector_Free(&m);
    /* A room vertex and a prop vertex never weld into one another. */
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    const double prop_lo[]={32,32,32},prop_hi[]={64,64,64};
    if(!EditorSector_AddBoxOfType(&m,prop_lo,prop_hi,"stone1",EDITOR_SECTOR_PROP_STATIC,NULL,error,sizeof(error)))
    {fprintf(stderr,"prop box: %s\n",error);abort();}
    a=vertex_at(&m,0,0,0);b=vertex_at(&m,32,32,32);ids[0]=a;ids[1]=b;
    assert(!EditorSector_MergeVerticesBest(&m,ids,2,error,sizeof(error))&&strstr(error,"different props"));
    EditorSector_Free(&m);
}
/* Two stacked L-shaped prisms exercise concave, sloped portal faces and
   non-convex shells without restricting sectors to horizontal polygons. */
static void make_concave_stack(editor_sector_map_t *m)
{
    const double xy[6][2]={{0,0},{128,0},{128,64},{64,64},{64,128},{0,128}};
    char error[256]={0};assert(EditorSector_Init(m));
    m->vertices=calloc(18,sizeof(*m->vertices));assert(m->vertices);m->num_vertices=18;
    for(size_t layer=0;layer<3;++layer)for(size_t i=0;i<6;++i){double *p=m->vertices[layer*6+i].position;
        p[0]=xy[i][0];p[1]=xy[i][1];p[2]=128*layer+p[0]*0.25+p[1]*0.125;}
    m->sectors=calloc(2,sizeof(*m->sectors));assert(m->sectors);m->num_sectors=2;
    for(size_t s=0;s<2;++s){editor_sector_t *sector=&m->sectors[s];sector->faces=calloc(8,sizeof(*sector->faces));assert(sector->faces);sector->num_faces=8;
        for(size_t f=0;f<8;++f){editor_sector_face_t *face=&sector->faces[f];face->num_vertices=f<2?6:4;face->vertices=calloc(face->num_vertices,sizeof(*face->vertices));assert(face->vertices);
            face->material=EditorSector_Material(m,"stone1");assert(face->material);face->portal_sector=face->portal_face=EDITOR_SECTOR_NO_PORTAL;}
        for(size_t i=0;i<6;++i){sector->faces[0].vertices[i]=s*6+5-i;sector->faces[1].vertices[i]=(s+1)*6+i;
            size_t *side=sector->faces[i+2].vertices;side[0]=s*6+i;side[1]=s*6+(i+1)%6;side[2]=(s+1)*6+(i+1)%6;side[3]=(s+1)*6+i;}
    }
    if(!EditorSector_Validate(m,error,sizeof(error))){fprintf(stderr,"concave shell: %s\n",error);abort();}
    if(!EditorSector_LinkPortal(m,0,1,1,0,error,sizeof(error))){fprintf(stderr,"concave portal: %s\n",error);abort();}
    assert(EditorSector_TriangulateFace(m,0,1,NULL,0)==4);
    size_t vertex=m->sectors[0].faces[1].vertices[0];double point[3];memcpy(point,m->vertices[vertex].position,sizeof(point));point[2]+=16;
    if(!EditorSector_SetVertex(m,vertex,point,error,sizeof(error))){fprintf(stderr,"concave portal corner: %s\n",error);abort();}
    assert(EditorSector_Validate(m,error,sizeof(error)));
    size_t player;assert(EditorMap_AddEntity(&m->entities,"info_player_start",&player));assert(EditorMap_SetProperty(&m->entities.entities[player],"origin","32 32 64"));
    size_t light;assert(EditorMap_AddEntity(&m->entities,"light",&light));assert(EditorMap_SetProperty(&m->entities.entities[light],"origin","32 32 96"));assert(EditorMap_SetProperty(&m->entities.entities[light],"light","400"));
}
static void test_knife(void)
{
    char error[256]={0};editor_sector_map_t m={0},copy={0};char *before=NULL,*after=NULL;size_t n=0,len=0;
    const double lo[]={0,0,0},hi[]={128,128,128},other_lo[]={128,0,0},other_hi[]={256,128,128};
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    const double a[]={0,32,0},b[]={0,32,128};
    if(!EditorSector_CutFace(&m,0,0,a,b,error,sizeof(error))){fprintf(stderr,"knife box: %s\n",error);abort();}
    assert(m.sectors[0].num_faces==7&&m.num_vertices==10&&EditorSector_Validate(&m,error,sizeof(error)));
    assert(!m.sectors[0].faces[0].source_group&&!m.sectors[0].faces[6].source_group);
    assert(EditorSector_Serialize(&m,&before,&len)&&EditorSector_Parse(&copy,before,len,error,sizeof(error)));
    assert(copy.sectors[0].num_faces==7&&!copy.sectors[0].faces[0].source_group&&!copy.sectors[0].faces[6].source_group);
    const double outside[]={0,32,129};
    assert(!EditorSector_CutFace(&copy,0,0,a,outside,error,sizeof(error)));
    assert(EditorSector_Serialize(&copy,&after,&n)&&n==len&&!memcmp(before,after,len));
    free(before);free(after);EditorSector_Free(&copy);EditorSector_Free(&m);

    /* One knife line crosses both pieces of a wall split in two. The shared
     * edge is cut once and both faces use that vertex. */
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    const double first_a[]={0,0,64},first_b[]={0,128,64};
    assert(EditorSector_CutFace(&m,0,0,first_a,first_b,error,sizeof(error)));
    const double across_a[]={0,64,128},across_b[]={0,64,0};
    if(!EditorSector_CutFaces(&m,0,0,across_a,across_b,error,sizeof(error)))
    {fprintf(stderr,"multi knife: %s\n",error);abort();}
    assert(m.sectors[0].num_faces==9&&EditorSector_Validate(&m,error,sizeof(error)));
    EditorSector_Free(&m);
    /* Endpoints within the knife weld distance use the corner vertices, so a
     * second cut adds only the one point where it crosses the shared edge. */
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    assert(EditorSector_CutFace(&m,0,0,first_a,first_b,error,sizeof(error)));
    const double near_a[]={0,0.05,128},near_b[]={0,127.95,0};
    if(!EditorSector_CutFaces(&m,0,0,near_a,near_b,error,sizeof(error)))
    {fprintf(stderr,"welded multi knife: %s\n",error);abort();}
    assert(m.sectors[0].num_faces==9&&m.num_vertices==11&&EditorSector_Validate(&m,error,sizeof(error)));
    EditorSector_Free(&m);

    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);expect_box(&m,other_lo,other_hi);
    assert(EditorSector_LinkPortal(&m,0,1,1,0,error,sizeof(error)));
    const double pa[]={128,48,0},pb[]={128,48,128};
    if(!EditorSector_CutFace(&m,0,1,pa,pb,error,sizeof(error))){fprintf(stderr,"knife portal: %s\n",error);abort();}
    assert(m.sectors[0].num_faces==7&&m.sectors[1].num_faces==7&&EditorSector_Validate(&m,error,sizeof(error)));
    assert(EditorSector_Serialize(&m,&before,&len)&&EditorSector_Parse(&copy,before,len,error,sizeof(error)));
    assert(EditorSector_Validate(&copy,error,sizeof(error)));free(before);EditorSector_Free(&copy);EditorSector_Free(&m);

    /* Cutting a neighboring nonportal face subdivides the shared portal edge
     * on both shells without splitting or breaking the portal itself. */
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);expect_box(&m,other_lo,other_hi);
    assert(EditorSector_LinkPortal(&m,0,1,1,0,error,sizeof(error)));
    const double ea[]={0,48,128},eb[]={128,48,128};
    if(!EditorSector_CutFace(&m,0,5,ea,eb,error,sizeof(error))){fprintf(stderr,"knife portal edge: %s\n",error);abort();}
    assert(m.sectors[0].num_faces==7&&m.sectors[1].num_faces==6);
    assert(m.sectors[0].faces[1].num_vertices==5&&m.sectors[1].faces[0].num_vertices==5);
    assert(EditorSector_Validate(&m,error,sizeof(error)));EditorSector_Free(&m);

    /* Deliberate knife pieces remain independent after save and link. */
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);expect_box(&m,other_lo,other_hi);
    assert(EditorSector_CutFace(&m,0,1,pa,pb,error,sizeof(error)));
    assert(EditorSector_CutFace(&m,1,0,pa,pb,error,sizeof(error)));
    assert(EditorSector_SetFaceMaterial(&m,0,1,"stone2",error,sizeof(error)));
    assert(strcmp(m.sectors[0].faces[1].material,m.sectors[0].faces[6].material));
    assert(EditorSector_Serialize(&m,&before,&len)&&EditorSector_Parse(&copy,before,len,error,sizeof(error)));free(before);
    assert(!strcmp(copy.sectors[0].faces[1].material,"stone2")&&!strcmp(copy.sectors[0].faces[6].material,"stone1"));
    if(!EditorSector_LinkPortal(&copy,0,1,1,0,error,sizeof(error)))
        assert(EditorSector_LinkPortal(&copy,0,1,1,6,error,sizeof(error)));
    assert(copy.sectors[0].faces[6].portal_sector==EDITOR_SECTOR_NO_PORTAL);
    assert(EditorSector_Validate(&copy,error,sizeof(error)));EditorSector_Free(&copy);EditorSector_Free(&m);
}
static void test_sharp_edges (void)
{
    char error[256]={0};editor_sector_map_t m={0},copy={0};const double lo[]={0,0,0},hi[]={128,128,128};
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    size_t a=vertex_at(&m,0,0,0),b=vertex_at(&m,128,0,0),c=vertex_at(&m,128,128,0);
    assert(EditorSector_SetEdgeSharp(&m,a,b,true,error,sizeof(error))&&EditorSector_EdgeSharp(&m,a,b)&&EditorSector_EdgeSharp(&m,b,a));
    assert(EditorSector_Validate(&m,error,sizeof(error)));
    char *text=NULL,*again=NULL;size_t length=0,again_length=0;
    assert(EditorSector_Serialize(&m,&text,&length)&&strstr(text,"SHARP_EDGES 1\n"));
    assert(EditorSector_Parse(&copy,text,length,error,sizeof(error))&&EditorSector_EdgeSharp(&copy,b,a));
    assert(EditorSector_Clone(&m,&copy));
    assert(EditorSector_SetEdgeSharp(&m,a,b,false,error,sizeof(error))&&!EditorSector_EdgeSharp(&m,a,b));
    assert(EditorSector_Serialize(&m,&again,&again_length)&&!strstr(again,"SHARP_EDGES"));
    assert(!EditorSector_SetEdgeSharp(&m,a,c,true,error,sizeof(error))&&strstr(error,"Not a sector edge"));
    free(text);free(again);EditorSector_Free(&copy);EditorSector_Free(&m);
}

static void test_point_open_world(void)
{
    editor_sector_map_t map={0};char error[256]={0};bool open=true,has=true;
    const double lo[]={0,0,0},hi[]={128,128,128},point[]={16,16,16},edge[]={0,32,32},outside[]={-1,32,32};
    assert(EditorSector_Init(&map));
    assert(EditorSector_QueryPointInOpenWorld(&map,point,&open,&has,error,sizeof error)&&!open&&!has);
    expect_box(&map,lo,hi);
    assert(EditorSector_QueryPointInOpenWorld(&map,point,&open,&has,error,sizeof error)&&open&&has);
    assert(EditorSector_QueryPointInOpenWorld(&map,edge,&open,&has,error,sizeof error)&&!open&&has);
    assert(EditorSector_QueryPointInOpenWorld(&map,outside,&open,&has,error,sizeof error)&&!open&&has);
    const double plo[]={32,32,32},phi[]={64,64,64},solid[]={48,48,48},prop_edge[]={32,48,48};
    assert(EditorSector_AddBoxOfType(&map,plo,phi,"stone1",EDITOR_SECTOR_PROP_MOVABLE,NULL,error,sizeof error));
    assert(EditorSector_QueryPointInOpenWorld(&map,solid,&open,&has,error,sizeof error)&&!open&&has);
    assert(EditorSector_QueryPointInOpenWorld(&map,prop_edge,&open,&has,error,sizeof error)&&!open&&has);
    assert(EditorSector_QueryPointInOpenWorld(&map,point,&open,&has,error,sizeof error)&&open&&has);
    const double points[][3]={{16,16,16},{48,48,48},{32,48,48},{0,32,32},{-1,32,32}};bool results[5];
    assert(EditorSector_QueryPointsInOpenWorld(&map,points,5,results,&has,error,sizeof error)&&has);
    assert(results[0]&&!results[1]&&!results[2]&&!results[3]&&!results[4]);
    assert(!EditorSector_QueryPointsInOpenWorld(&map,points,1025,results,&has,error,sizeof error));
    const double invalid[]={NAN,0,0};
    assert(!EditorSector_QueryPointInOpenWorld(&map,invalid,&open,&has,error,sizeof error)&&*error);
    editor_sector_prop_type_t saved=map.sectors[0].prop_type;map.sectors[0].prop_type=(editor_sector_prop_type_t)99;
    assert(!EditorSector_QueryPointInOpenWorld(&map,point,&open,&has,error,sizeof error)&&*error);
    map.sectors[0].prop_type=saved;EditorSector_Free(&map);
    make_concave_stack(&map);
    const double inside_l[]={32,96,64},notch[]={96,96,64};
    assert(EditorSector_QueryPointInOpenWorld(&map,inside_l,&open,&has,error,sizeof error)&&open&&has);
    assert(EditorSector_QueryPointInOpenWorld(&map,notch,&open,&has,error,sizeof error)&&!open&&has);
    EditorSector_Free(&map);
}
static void test_light_color_points(void)
{
    editor_sector_map_t map={0},undo={0},redo={0},loaded={0};editor_map_t compiled={0};
    char error[256]={0};const double lo[3]={0,0,0},hi[3]={128,128,128},origin[3]={32,48,64},rgb[3]={1.0/255,.25,1};
    double got[3];size_t light;
    assert(EditorSector_Init(&map));expect_box(&map,lo,hi);
    assert(EditorMap_AddLight(&map.entities,origin,&light));
    assert(EditorSector_Clone(&undo,&map));
    assert(EditorMap_SetLightColor(&map.entities,light,rgb));
    assert(EditorSector_Clone(&redo,&map));
    assert(EditorSector_Clone(&map,&undo));
    assert(EditorMap_GetLightColor(&map.entities,light,got)&&got[0]==1&&got[1]==1&&got[2]==1);
    assert(EditorSector_Clone(&map,&redo));
    assert(EditorMap_GetLightColor(&map.entities,light,got)&&!memcmp(got,rgb,sizeof(got)));
    char *text=NULL;size_t length;
    assert(EditorSector_Serialize(&map,&text,&length));
    assert(EditorSector_Parse(&loaded,text,length,error,sizeof(error)));free(text);
    assert(EditorMap_GetLightColor(&loaded.entities,light,got)&&!memcmp(got,rgb,sizeof(got)));
    assert(EditorSector_Compile(&loaded,&compiled,error,sizeof(error)));
    bool found=false;for(size_t i=1;i<compiled.num_entities;++i)
        if(EditorMap_GetLightColor(&compiled,i,got)){assert(!memcmp(got,rgb,sizeof(got)));found=true;}
    assert(found);EditorMap_Free(&compiled);
    EditorSector_Free(&map);EditorSector_Free(&undo);EditorSector_Free(&redo);EditorSector_Free(&loaded);
}
static void test_static_model_points(void)
{
    editor_sector_map_t source={0},loaded={0};editor_map_t compiled={0};char error[256]={0};
    assert(EditorSector_Init(&source));const double mins[3]={0,0,0},maxs[3]={128,128,128},origin[3]={32,48,64};
    expect_box(&source,mins,maxs);size_t index;
    assert(EditorMap_AddModel(&source.entities,"progs/sponza.md5mesh",origin,&index));
    editor_map_model_t model;assert(EditorMap_GetModel(&source.entities,index,&model));
    model.angles[1]=90;model.modelscale=2;model.skin=1;model.collision=false;
    assert(EditorMap_SetModel(&source.entities,index,&model));
    char *text=NULL;size_t length=0;assert(EditorSector_Serialize(&source,&text,&length));
    assert(EditorSector_Parse(&loaded,text,length,error,sizeof(error)));free(text);
    assert(EditorMap_GetModel(&loaded.entities,index,&model)&&model.angles[1]==90&&model.modelscale==2&&model.skin==1&&!model.collision);
    assert(EditorSector_Compile(&loaded,&compiled,error,sizeof(error)));
    bool found=false;for(size_t i=1;i<compiled.num_entities;++i)if(EditorMap_GetModel(&compiled,i,&model))
    {assert(!strcmp(model.model,"progs/sponza.md5mesh")&&model.origin[0]==32&&model.origin[1]==48&&model.origin[2]==64);found=true;}
    assert(found);EditorMap_Free(&compiled);EditorSector_Free(&source);EditorSector_Free(&loaded);
}
/* Two stacked rooms joined by a portal, with a prop standing in the lower. */
static void make_linked_rooms(editor_sector_map_t *m)
{
    char error[256]={0};
    const double lo[]={-128,-128,0},hi[]={128,128,128},up_lo[]={-128,-128,128},up_hi[]={128,128,256},p_lo[]={-16,-16,0},p_hi[]={16,16,32};
    assert(EditorSector_Init(m));expect_box(m,lo,hi);expect_box(m,up_lo,up_hi);
    assert(EditorSector_AddBoxOfType(m,p_lo,p_hi,"stone1",EDITOR_SECTOR_PROP_STATIC,NULL,error,sizeof(error)));
    assert(EditorSector_LinkPortal(m,0,5,1,4,error,sizeof(error)));
}
static void test_translate_many(void)
{
    char error[256]={0};editor_sector_map_t m={0},before={0};const double delta[3]={64,-32,16},nothing[3]={NAN,0,0};
    make_linked_rooms(&m);assert(EditorSector_Clone(&before,&m));
    /* Both rooms and the prop move as one rigid group: every vertex by the
     * same amount, the portal still paired, the document still valid. */
    const size_t all[]={0,1,2,1};
    assert(EditorSector_TranslateMany(&m,all,4,delta,error,sizeof(error)));
    assert(m.num_vertices==before.num_vertices);
    for(size_t i=0;i<m.num_vertices;++i)for(int k=0;k<3;++k)assert(m.vertices[i].position[k]==before.vertices[i].position[k]+delta[k]);
    assert(m.sectors[0].faces[5].portal_sector==1&&m.sectors[1].faces[4].portal_sector==0&&EditorSector_Validate(&m,error,sizeof(error)));
    /* A room moved alone takes the shared opening with it, which shears the
     * other room; moving both is what keeps their shapes. */
    editor_sector_map_t alone={0};assert(EditorSector_Clone(&alone,&before));
    const size_t lower[]={0};
    if(EditorSector_TranslateMany(&alone,lower,1,delta,error,sizeof(error))){
        /* The upper room's ceiling stayed where it was while its floor followed. */
        bool ceiling_stayed=true,floor_moved=false;
        for(size_t i=0;i<alone.num_vertices;++i){
            const double *was=before.vertices[i].position,*now=alone.vertices[i].position;
            if(was[2]==256)ceiling_stayed=ceiling_stayed&&now[0]==was[0]&&now[1]==was[1]&&now[2]==was[2];
            if(was[2]==128)floor_moved=floor_moved||now[0]!=was[0];
        }
        assert(ceiling_stayed&&floor_moved);
    }
    EditorSector_Free(&alone);
    /* Failures leave the document alone; an empty list is a successful no-op. */
    editor_sector_map_t same={0};assert(EditorSector_Clone(&same,&m));
    const size_t bad[]={0,7};
    assert(!EditorSector_TranslateMany(&m,bad,2,delta,error,sizeof(error))&&!EditorSector_TranslateMany(&m,all,4,nothing,error,sizeof(error)));
    assert(!EditorSector_TranslateMany(&m,NULL,2,delta,error,sizeof(error))&&!EditorSector_TranslateMany(&m,all,4,NULL,error,sizeof(error)));
    assert(EditorSector_TranslateMany(&m,NULL,0,delta,error,sizeof(error)));
    for(size_t i=0;i<m.num_vertices;++i)for(int k=0;k<3;++k)assert(m.vertices[i].position[k]==same.vertices[i].position[k]);
    /* The single-sector call is the same operation with one entry. */
    const double back[3]={-64,32,-16};const size_t prop[]={2};
    editor_sector_map_t one={0},many={0};assert(EditorSector_Clone(&one,&m)&&EditorSector_Clone(&many,&m));
    assert(EditorSector_Translate(&one,2,back,error,sizeof(error))&&EditorSector_TranslateMany(&many,prop,1,back,error,sizeof(error)));
    for(size_t i=0;i<one.num_vertices;++i)for(int k=0;k<3;++k)assert(one.vertices[i].position[k]==many.vertices[i].position[k]);
    EditorSector_Free(&one);EditorSector_Free(&many);EditorSector_Free(&same);EditorSector_Free(&before);EditorSector_Free(&m);
}
static void test_remove_many(void)
{
    char error[256]={0};editor_sector_map_t m={0};
    make_linked_rooms(&m);
    /* Removing the lower room and the prop leaves the upper room as sector 0,
     * with its side of the portal closed. */
    const size_t gone[]={2,0,2};
    assert(EditorSector_RemoveMany(&m,gone,3,error,sizeof(error)));
    assert(m.num_sectors==1&&m.sectors[0].prop_type==EDITOR_SECTOR_WORLD&&m.sectors[0].faces[4].portal_sector==EDITOR_SECTOR_NO_PORTAL);
    assert(EditorSector_Validate(&m,error,sizeof(error)));
    double top=-1e9;for(size_t f=0;f<m.sectors[0].num_faces;++f)for(size_t i=0;i<m.sectors[0].faces[f].num_vertices;++i)
        if(m.vertices[m.sectors[0].faces[f].vertices[i]].position[2]>top)top=m.vertices[m.sectors[0].faces[f].vertices[i]].position[2];
    assert(top==256);
    /* An invalid index removes nothing; an empty list succeeds. */
    const size_t bad[]={0,1};
    assert(!EditorSector_RemoveMany(&m,bad,2,error,sizeof(error))&&m.num_sectors==1);
    assert(!EditorSector_RemoveMany(&m,NULL,1,error,sizeof(error))&&EditorSector_RemoveMany(&m,NULL,0,error,sizeof(error))&&m.num_sectors==1);
    EditorSector_Free(&m);
    /* A link between two survivors is kept, renumbered. */
    make_linked_rooms(&m);
    const double far_lo[]={512,512,0},far_hi[]={640,640,128};expect_box(&m,far_lo,far_hi);
    /* Rooms 0 and 1, prop 2, far room 3: without the prop the rooms stay linked. */
    const size_t prop[]={2};
    assert(EditorSector_RemoveMany(&m,prop,1,error,sizeof(error))&&m.num_sectors==3);
    assert(m.sectors[0].faces[5].portal_sector==1&&m.sectors[1].faces[4].portal_sector==0&&EditorSector_Validate(&m,error,sizeof(error)));
    EditorSector_Free(&m);
}
static void sector_extent(const editor_sector_map_t *m,size_t sector,double lo[3],double hi[3])
{
    for(int k=0;k<3;++k){lo[k]=1e30;hi[k]=-1e30;}
    for(size_t f=0;f<m->sectors[sector].num_faces;++f)for(size_t i=0;i<m->sectors[sector].faces[f].num_vertices;++i)for(int k=0;k<3;++k){
        double p=m->vertices[m->sectors[sector].faces[f].vertices[i]].position[k];if(p<lo[k])lo[k]=p;if(p>hi[k])hi[k]=p;}
}
static size_t count_portals(const editor_sector_map_t *m,size_t sector)
{
    size_t n=0;for(size_t f=0;f<m->sectors[sector].num_faces;++f)n+=m->sectors[sector].faces[f].portal_sector!=EDITOR_SECTOR_NO_PORTAL;return n;
}
static void test_merge_rooms(void)
{
    char error[256]={0};editor_sector_map_t m={0};editor_map_t compiled={0};size_t merged=99;double lo[3],hi[3];
    /* Two stacked rooms joined by their whole shared face, and a prop. The
     * list may repeat a room, in any order. */
    make_linked_rooms(&m);
    assert(EditorSector_SetFaceMaterial(&m,1,5,"metal1",error,sizeof(error)));
    m.sectors[0].faces[0].source_group=m.sectors[0].faces[1].source_group=1;
    m.sectors[1].faces[0].source_group=m.sectors[1].faces[1].source_group=1;
    const size_t both[]={1,0,1};
    if(!EditorSector_MergeRooms(&m,both,3,&merged,error,sizeof(error))){fprintf(stderr,"merge: %s\n",error);abort();}
    /* One room of ten faces remains as sector 0, with no opening; the prop
     * moved down a number and is untouched. */
    assert(merged==0&&m.num_sectors==2&&m.sectors[0].prop_type==EDITOR_SECTOR_WORLD&&m.sectors[1].prop_type==EDITOR_SECTOR_PROP_STATIC);
    assert(m.sectors[0].num_faces==10&&m.sectors[1].num_faces==6&&!count_portals(&m,0));
    assert(EditorSector_Validate(&m,error,sizeof(error)));
    sector_extent(&m,0,lo,hi);assert(lo[0]==-128&&lo[1]==-128&&lo[2]==0&&hi[0]==128&&hi[1]==128&&hi[2]==256);
    /* Faces keep their materials, lower room first, and face groups from
     * different rooms stay distinct. */
    assert(!strcmp(m.sectors[0].faces[9].material,"metal1")&&!strcmp(m.sectors[0].faces[0].material,"stone1"));
    assert(m.sectors[0].faces[0].source_group==1&&m.sectors[0].faces[1].source_group==1&&m.sectors[0].faces[2].source_group==0);
    assert(m.sectors[0].faces[5].source_group==2&&m.sectors[0].faces[6].source_group==2&&m.sectors[0].faces[7].source_group==0);
    assert(EditorSector_Compile(&m,&compiled,error,sizeof(error)));assert_brush_planes_usable(&compiled);EditorMap_Free(&compiled);
    EditorSector_Free(&m);

    /* Refusals leave the document exactly as it was. */
    make_linked_rooms(&m);
    const double far_lo[]={512,512,0},far_hi[]={640,640,128};expect_box(&m,far_lo,far_hi); /* rooms 0 and 1, prop 2, far room 3 */
    char *before=NULL,*after=NULL;size_t before_length=0,after_length=0;assert(EditorSector_Serialize(&m,&before,&before_length));
    const size_t one[]={0,0},with_prop[]={0,1,2},apart[]={0,3},chain[]={1,0,3},bad[]={0,4};
    assert(!EditorSector_MergeRooms(&m,one,2,&merged,error,sizeof(error))&&strstr(error,"at least two"));
    assert(!EditorSector_MergeRooms(&m,one,1,&merged,error,sizeof(error))&&!EditorSector_MergeRooms(&m,NULL,0,&merged,error,sizeof(error)));
    assert(!EditorSector_MergeRooms(&m,NULL,2,&merged,error,sizeof(error)));
    assert(!EditorSector_MergeRooms(&m,with_prop,3,&merged,error,sizeof(error))&&strstr(error,"prop"));
    assert(!EditorSector_MergeRooms(&m,apart,2,&merged,error,sizeof(error))&&strstr(error,"joined by portals"));
    assert(!EditorSector_MergeRooms(&m,chain,3,&merged,error,sizeof(error))&&strstr(error,"sector 3"));
    assert(!EditorSector_MergeRooms(&m,bad,2,&merged,error,sizeof(error))&&strstr(error,"Invalid"));
    assert(EditorSector_Serialize(&m,&after,&after_length)&&after_length==before_length&&!memcmp(before,after,before_length));
    free(before);free(after);
    /* Rooms that touch without a portal are still two rooms. */
    assert(EditorSector_UnlinkPortal(&m,0,5,error,sizeof(error)));
    const size_t touching[]={0,1};
    assert(!EditorSector_MergeRooms(&m,touching,2,&merged,error,sizeof(error))&&strstr(error,"joined by portals")&&m.num_sectors==4);
    EditorSector_Free(&m);

    /* A saved document can number the points of an opening separately on
     * its two sides. The merged shell must still close. */
    make_linked_rooms(&m);
    for(int corner=0;corner<4;++corner)duplicate_sector_vertex(&m,1,vertex_at(&m,corner&1?128:-128,corner&2?128:-128,128));
    assert(EditorSector_Validate(&m,error,sizeof(error)));
    if(!EditorSector_MergeRooms(&m,touching,2,NULL,error,sizeof(error))){fprintf(stderr,"merge separate vertices: %s\n",error);abort();}
    assert(m.num_sectors==2&&m.sectors[0].num_faces==10&&EditorSector_Validate(&m,error,sizeof(error)));
    EditorSector_Free(&m);

    /* A tower whose rooms are not numbered in order of height: 0, 2, 1, 3
     * from the bottom. Each is reached through the one below it. */
    assert(EditorSector_Init(&m));
    static const double levels[4]={0,256,128,384};
    for(int room=0;room<4;++room){const double lo[]={-64,-64,levels[room]},hi[]={64,64,levels[room]+128};expect_box(&m,lo,hi);}
    assert(EditorSector_LinkPortal(&m,0,5,2,4,error,sizeof(error))&&EditorSector_LinkPortal(&m,2,5,1,4,error,sizeof(error))&&
        EditorSector_LinkPortal(&m,1,5,3,4,error,sizeof(error)));
    const size_t tower[]={0,1,2,3};
    if(!EditorSector_MergeRooms(&m,tower,4,&merged,error,sizeof(error))){fprintf(stderr,"merge tower: %s\n",error);abort();}
    assert(merged==0&&m.num_sectors==1&&m.sectors[0].num_faces==18&&EditorSector_Validate(&m,error,sizeof(error)));
    sector_extent(&m,0,lo,hi);assert(lo[2]==0&&hi[2]==512);
    EditorSector_Free(&m);

    /* Rooms whose shared wall is only half open would be left with a
     * sheet of wall inside the merged room. That is refused. */
    const double room_lo[]={-128,-128,0},room_hi[]={128,128,128},up_lo[]={-128,-128,128},up_hi[]={128,128,256};
    const double cut_a[]={-128,0,128},cut_b[]={128,0,128};
    assert(EditorSector_Init(&m));expect_box(&m,room_lo,room_hi);expect_box(&m,up_lo,up_hi);
    assert(EditorSector_CutFace(&m,0,5,cut_a,cut_b,error,sizeof(error))&&EditorSector_CutFace(&m,1,4,cut_a,cut_b,error,sizeof(error)));
    assert(m.sectors[0].num_faces==7&&m.sectors[1].num_faces==7);
    assert(EditorSector_LinkPortal(&m,0,5,1,4,error,sizeof(error))||EditorSector_LinkPortal(&m,0,5,1,6,error,sizeof(error)));
    assert(EditorSector_Validate(&m,error,sizeof(error)));
    assert(!EditorSector_MergeRooms(&m,touching,2,&merged,error,sizeof(error))&&m.num_sectors==2&&m.sectors[0].num_faces==7&&count_portals(&m,0)==1);
    assert(EditorSector_Validate(&m,error,sizeof(error)));
    EditorSector_Free(&m);
}
/* Each distinct material name is held once by a map, and faces point to it. */
static void test_material_names(void)
{
    char error[256]={0};editor_sector_map_t m={0},copy={0};
    const double lo[]={0,0,0},hi[]={64,64,64},lo2[]={128,0,0},hi2[]={192,64,64};
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);expect_box(&m,lo2,hi2);
    /* Twelve faces, one name. */
    assert(m.num_materials==1&&!strcmp(m.materials[0],"stone1"));
    for(size_t s=0;s<2;++s)for(size_t f=0;f<6;++f)assert(m.sectors[s].faces[f].material==m.materials[0]);
    assert(sizeof(m.sectors[0].faces[0].material)==sizeof(char *));
    /* Asking for a name gives the map's one copy of it. */
    const char *stone=EditorSector_Material(&m,"stone1"),*brick=EditorSector_Material(&m,"walls/brick_red");
    assert(stone==m.materials[0]&&brick&&brick!=stone&&!strcmp(brick,"walls/brick_red")&&m.num_materials==2);
    assert(EditorSector_Material(&m,"walls/brick_red")==brick&&m.num_materials==2);
    /* A name may be 255 characters, and no more; and nothing a document's text cannot hold. */
    char longest[300];memset(longest,'a',255);longest[255]=0;
    const char *kept=EditorSector_Material(&m,longest);assert(kept&&strlen(kept)==255&&m.num_materials==3);
    memset(longest,'a',256);longest[256]=0;assert(!EditorSector_Material(&m,longest));
    assert(!EditorSector_Material(&m,"")&&!EditorSector_Material(&m,NULL)&&!EditorSector_Material(&m,"two words")&&!EditorSector_Material(&m,"q\"uote"));
    assert(!EditorSector_Material(&m,"br{ace")&&!EditorSector_Material(&m,"br}ace")&&!EditorSector_Material(&m,"par(en")&&!EditorSector_Material(&m,"par)en"));
    assert(!EditorSector_Material(&m,"caf\xc3\xa9")&&!EditorSector_Material(&m,"tab\tbed")&&!EditorSector_Material(NULL,"stone1")&&m.num_materials==3);
    /* Setting a face's material. */
    memset(longest,'b',255);longest[255]=0;
    assert(EditorSector_SetFaceMaterial(&m,1,2,"walls/brick_red",error,sizeof(error))&&m.sectors[1].faces[2].material==brick);
    assert(EditorSector_SetFaceMaterial(&m,0,5,longest,error,sizeof(error))&&!strcmp(m.sectors[0].faces[5].material,longest)&&m.num_materials==4);
    assert(!EditorSector_SetFaceMaterial(&m,2,0,"stone1",error,sizeof(error))&&!EditorSector_SetFaceMaterial(&m,0,6,"stone1",error,sizeof(error)));
    assert(!EditorSector_SetFaceMaterial(&m,0,0,"two words",error,sizeof(error))&&strstr(error,"Invalid material")&&m.sectors[0].faces[0].material==stone);
    assert(!EditorSector_SetFaceMaterial(&m,0,0,NULL,error,sizeof(error))&&!EditorSector_SetFaceMaterial(NULL,0,0,"stone1",error,sizeof(error)));
    assert(EditorSector_Validate(&m,error,sizeof(error)));
    /* A copy has its own names, and only those some face still uses: the
     * all-a name was never given to a face. */
    assert(EditorSector_Clone(&copy,&m)&&copy.num_materials==3);
    for(size_t i=0;i<copy.num_materials;++i)for(size_t j=0;j<m.num_materials;++j)assert(copy.materials[i]!=m.materials[j]);
    assert(!strcmp(copy.sectors[1].faces[2].material,"walls/brick_red")&&copy.sectors[1].faces[2].material!=brick);
    assert(copy.sectors[0].faces[0].material==copy.sectors[1].faces[0].material&&!strcmp(copy.sectors[0].faces[5].material,longest));
    /* The copy does not depend on the original. */
    EditorSector_Free(&m);assert(!m.materials&&!m.num_materials);
    assert(!strcmp(copy.sectors[0].faces[0].material,"stone1")&&EditorSector_Validate(&copy,error,sizeof(error)));
    /* Saved and read back, long names and folders included. */
    char *text=NULL;size_t length=0;editor_sector_map_t loaded={0};
    assert(EditorSector_Serialize(&copy,&text,&length)&&EditorSector_Parse(&loaded,text,length,error,sizeof(error)));
    assert(loaded.num_materials==3&&!strcmp(loaded.sectors[1].faces[2].material,"walls/brick_red")&&!strcmp(loaded.sectors[0].faces[5].material,longest));
    assert(loaded.sectors[0].faces[0].material==loaded.sectors[1].faces[3].material);
    /* A file with a name too long, or one no document could have written, is refused. */
    char *edited=malloc(length+64);assert(edited);
    char *at=strstr(text,longest);assert(at);size_t before=(size_t)(at-text);
    memcpy(edited,text,before+255);edited[before+255]='b';memcpy(edited+before+256,at+255,length-before-255+1);
    assert(!EditorSector_Parse(&loaded,edited,length+1,error,sizeof(error))&&loaded.num_materials==3&&!strstr(error,"emory"));
    memcpy(edited,text,length+1);edited[before+5]='"';
    assert(!EditorSector_Parse(&loaded,edited,length,error,sizeof(error))&&loaded.num_materials==3&&!strstr(error,"emory"));
    free(edited);free(text);
    /* A face left without a material is not a valid document. */
    loaded.sectors[0].faces[0].material=NULL;assert(!EditorSector_Validate(&loaded,error,sizeof(error))&&strstr(error,"invalid data"));
    EditorSector_Free(&loaded);EditorSector_Free(&copy);
}
/* Parse a document's text with one piece of it replaced. */
static bool parses_with(const char *text,const char *old,const char *new_text)
{
    const char *at=strstr(text,old);assert(at&&!strstr(at+1,old));
    size_t before=(size_t)(at-text),n=strlen(text)-strlen(old)+strlen(new_text);char *changed=malloc(n+1),error[256]={0};
    memcpy(changed,text,before);memcpy(changed+before,new_text,strlen(new_text));strcpy(changed+before+strlen(new_text),at+strlen(old));
    editor_sector_map_t parsed={0};bool ok=EditorSector_Parse(&parsed,changed,n,error,sizeof(error));
    EditorSector_Free(&parsed);free(changed);return ok;
}
/* The compiled world shows a material only on the authored face itself.
 * A back or side face offset from it would put that material outside the
 * room; an extruded wall shell used to do exactly that. */
static void test_no_shell_extrusion(void)
{
    char error[256]={0};editor_sector_map_t m={0};editor_map_t compiled={0};
    const double lo[]={0,0,0},hi[]={128,128,128};
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    assert(EditorSector_Compile(&m,&compiled,error,sizeof(error)));assert_brush_planes_usable(&compiled);
    size_t shown=0;
    for(size_t e=0;e<compiled.num_entities;++e)for(size_t b=0;b<compiled.entities[e].num_brushes;++b)
        for(size_t f=0;f<compiled.entities[e].brushes[b].num_faces;++f){
            const editor_map_face_t *face=&compiled.entities[e].brushes[b].faces[f];
            if(strcmp(face->mapping,"stone1 0 0 0 1 1"))continue;
            ++shown;
            for(int v=0;v<3;++v)for(int k=0;k<3;++k)
                assert(face->points[v][k]>=lo[k]-1e-6&&face->points[v][k]<=hi[k]+1e-6);
        }
    assert(shown>=6);EditorMap_Free(&compiled);EditorSector_Free(&m);
}
static size_t count_mappings(const editor_map_t *map,const char *mapping)
{
    size_t n=0;
    for(size_t e=0;e<map->num_entities;++e)for(size_t b=0;b<map->entities[e].num_brushes;++b)for(size_t f=0;f<map->entities[e].brushes[b].num_faces;++f)
        if(!strcmp(map->entities[e].brushes[b].faces[f].mapping,mapping))++n;
    return n;
}
/* QBSP derives each brush plane from three points and rejects a face whose
 * normal is shorter than 1e-6. Compiled brushes must never contain one, or
 * the clip hulls can shoot off toward the winding limit. */
static void assert_brush_planes_usable(const editor_map_t *map)
{
    for(size_t e=0;e<map->num_entities;++e)for(size_t b=0;b<map->entities[e].num_brushes;++b)
        for(size_t f=0;f<map->entities[e].brushes[b].num_faces;++f){
            const double (*p)[3]=map->entities[e].brushes[b].faces[f].points;double u[3],v[3],cross[3];
            for(int k=0;k<3;++k){u[k]=p[1][k]-p[0][k];v[k]=p[2][k]-p[0][k];}
            cross[0]=u[1]*v[2]-u[2]*v[1];cross[1]=u[2]*v[0]-u[0]*v[2];cross[2]=u[0]*v[1]-u[1]*v[0];
            assert(isfinite(cross[0])&&isfinite(cross[1])&&isfinite(cross[2]));
            assert(cross[0]*cross[0]+cross[1]*cross[1]+cross[2]*cross[2]>2.0e-12);
            /* QBSP heals edges below 0.0001, which can turn a needle face into
             * two points and stop the build. Clipped cells are welded first. */
            for(int e=0;e<3;++e){
                double edge[3];for(int k=0;k<3;++k)edge[k]=p[(e+1)%3][k]-p[e][k];
                assert(edge[0]*edge[0]+edge[1]*edge[1]+edge[2]*edge[2]>4.0e-8);
            }
        }
}
static bool same_alignment(const editor_sector_face_t *face,double s0,double s1,double c0,double c1,double r)
{
    editor_sector_alignment_t a;bool any=EditorSector_FaceAlignment(face,&a);
    return a.shift[0]==s0&&a.shift[1]==s1&&a.scale[0]==c0&&a.scale[1]==c1&&a.rotation==r&&any==(s0!=0||s1!=0||c0!=1||c1!=1||r!=0);
}
/* The face of a sector that lies in the plane where one coordinate has a value. */
static size_t face_on(const editor_sector_map_t *m,size_t sector,int axis,double value)
{
    for(size_t f=0;f<m->sectors[sector].num_faces;++f){const editor_sector_face_t *face=&m->sectors[sector].faces[f];bool on=true;
        for(size_t v=0;v<face->num_vertices;++v)if(m->vertices[face->vertices[v]].position[axis]!=value)on=false;
        if(on)return f;}
    assert(!"no such face");return 0;
}
static void test_alignment(void)
{
    char error[256]={0},*text=NULL,*again=NULL;size_t length=0,again_length=0;editor_sector_map_t m={0},copy={0};editor_map_t compiled={0};
    const double lo[]={0,0,0},hi[]={128,128,128},side_lo[]={128,32,0},side_hi[]={192,96,64},p_lo[]={32,32,0},p_hi[]={48,48,16};
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);expect_box(&m,side_lo,side_hi);
    assert(EditorSector_AddBoxOfType(&m,p_lo,p_hi,"stone1",EDITOR_SECTOR_PROP_DYNAMIC,NULL,error,sizeof(error)));
    const size_t east=face_on(&m,0,0,128),floor=face_on(&m,0,2,0),prop_top=face_on(&m,2,2,16);
    /* A new face is not aligned, which reads as a scale of one; and a
     * document without alignment says nothing of it. */
    for(size_t s=0;s<m.num_sectors;++s)for(size_t f=0;f<m.sectors[s].num_faces;++f)assert(same_alignment(&m.sectors[s].faces[f],0,0,1,1,0));
    assert(m.sectors[0].faces[east].alignment.scale[0]==0);
    assert(EditorSector_Serialize(&m,&text,&length)&&!strstr(text,"FACE_ALIGNMENT"));
    assert(EditorSector_Compile(&m,&compiled,error,sizeof(error)));assert_brush_planes_usable(&compiled);
    size_t plain=count_mappings(&compiled,"stone1 0 0 0 1 1"),skip=count_mappings(&compiled,"skip 0 0 0 1 1"),faces=0;
    for(size_t e=0;e<compiled.num_entities;++e)for(size_t b=0;b<compiled.entities[e].num_brushes;++b)faces+=compiled.entities[e].brushes[b].num_faces;
    assert(plain&&skip&&plain+skip==faces);EditorMap_Free(&compiled);free(text);text=NULL;

    /* Setting one. A whole turn or more is the same turn within one. */
    const editor_sector_alignment_t laid={{8,-16},{2,0.5},30},turned={{0,0},{1,1},390},back={{0,0},{0,-2},-450};
    assert(EditorSector_SetFaceAlignment(&m,0,east,&laid,error,sizeof(error))&&same_alignment(&m.sectors[0].faces[east],8,-16,2,0.5,30));
    assert(EditorSector_SetFaceAlignment(&m,0,floor,&turned,error,sizeof(error))&&same_alignment(&m.sectors[0].faces[floor],0,0,1,1,30));
    /* A scale of zero is one; a negative one mirrors. */
    assert(EditorSector_SetFaceAlignment(&m,2,prop_top,&back,error,sizeof(error))&&same_alignment(&m.sectors[2].faces[prop_top],0,0,1,-2,-90));
    for(size_t f=0;f<6;++f)if(f!=east&&f!=floor)assert(same_alignment(&m.sectors[0].faces[f],0,0,1,1,0));
    /* What cannot be used changes nothing. */
    const editor_sector_alignment_t bad[]={{{NAN,0},{1,1},0},{{0,INFINITY},{1,1},0},{{0,0},{NAN,1},0},{{0,0},{1,INFINITY},0},{{0,0},{1,1},NAN},{{0,0},{1,1},INFINITY},
        {{EDITOR_SECTOR_SHIFT_LIMIT+1,0},{1,1},0},{{0,-EDITOR_SECTOR_SHIFT_LIMIT-1},{1,1},0},{{0,0},{EDITOR_SECTOR_SCALE_MIN/2,1},0},{{0,0},{1,-EDITOR_SECTOR_SCALE_MAX*2},0}};
    for(size_t i=0;i<sizeof(bad)/sizeof(bad[0]);++i){error[0]=0;
        assert(!EditorSector_SetFaceAlignment(&m,0,east,&bad[i],error,sizeof(error))&&strstr(error,"alignment")&&same_alignment(&m.sectors[0].faces[east],8,-16,2,0.5,30));}
    const editor_sector_alignment_t edge={{EDITOR_SECTOR_SHIFT_LIMIT,-EDITOR_SECTOR_SHIFT_LIMIT},{EDITOR_SECTOR_SCALE_MIN,-EDITOR_SECTOR_SCALE_MAX},359.5};
    assert(EditorSector_SetFaceAlignment(&m,1,0,&edge,error,sizeof(error))&&same_alignment(&m.sectors[1].faces[0],EDITOR_SECTOR_SHIFT_LIMIT,-EDITOR_SECTOR_SHIFT_LIMIT,EDITOR_SECTOR_SCALE_MIN,-EDITOR_SECTOR_SCALE_MAX,359.5));
    /* Any one value makes a face an aligned one. */
    const editor_sector_alignment_t ones[]={{{1,0},{1,1},0},{{0,1},{1,1},0},{{0,0},{2,1},0},{{0,0},{1,2},0},{{0,0},{1,1},1},{{0,0},{0,0},0}};
    for(size_t i=0;i<sizeof(ones)/sizeof(ones[0]);++i)
        assert(EditorSector_SetFaceAlignment(&m,1,0,&ones[i],error,sizeof(error))&&EditorSector_FaceAlignment(&m.sectors[1].faces[0],NULL)==(i<5));
    const editor_sector_alignment_t none={{0,0},{1,1},0};
    assert(EditorSector_SetFaceAlignment(&m,1,0,&none,error,sizeof(error))&&same_alignment(&m.sectors[1].faces[0],0,0,1,1,0));
    assert(!EditorSector_SetFaceAlignment(&m,3,0,&laid,error,sizeof(error))&&!EditorSector_SetFaceAlignment(&m,0,6,&laid,error,sizeof(error)));
    assert(!EditorSector_SetFaceAlignment(&m,0,east,NULL,error,sizeof(error))&&!EditorSector_SetFaceAlignment(NULL,0,east,&laid,error,sizeof(error)));
    assert(EditorSector_Validate(&m,error,sizeof(error)));

    /* The document lists the aligned faces, and reads back the same. */
    char line[160];
    assert(EditorSector_Serialize(&m,&text,&length)&&strstr(text,"FACE_ALIGNMENT 3\n"));
    snprintf(line,sizeof(line),"\n0 %zu 8 -16 2 0.5 30\n",east);assert(strstr(text,line));
    snprintf(line,sizeof(line),"\n2 %zu 0 0 1 -2 -90\n",prop_top);assert(strstr(text,line));
    assert(strstr(text,"FACE_ALIGNMENT")>strstr(text,"SECTOR_PROPS")&&strstr(text,"FACE_ALIGNMENT")<strstr(text,"ENTITIES"));
    assert(EditorSector_Parse(&copy,text,length,error,sizeof(error)));
    assert(same_alignment(&copy.sectors[0].faces[east],8,-16,2,0.5,30)&&same_alignment(&copy.sectors[0].faces[floor],0,0,1,1,30)&&same_alignment(&copy.sectors[2].faces[prop_top],0,0,1,-2,-90));
    assert(same_alignment(&copy.sectors[1].faces[0],0,0,1,1,0));
    assert(EditorSector_Serialize(&copy,&again,&again_length)&&again_length==length&&!memcmp(text,again,length));free(again);again=NULL;
    EditorSector_Free(&copy);
    /* A list that is not what it says is refused. */
    snprintf(line,sizeof(line),"0 %zu 8 -16 2 0.5 30\n",east);
    char changed[200];
    assert(parses_with(text,line,line));
    snprintf(changed,sizeof(changed),"0 %zu 8 -16 2 0.5 31\n",east);assert(parses_with(text,line,changed));
    snprintf(changed,sizeof(changed),"0 6 8 -16 2 0.5 30\n");assert(!parses_with(text,line,changed));           /* no such face */
    snprintf(changed,sizeof(changed),"3 %zu 8 -16 2 0.5 30\n",east);assert(!parses_with(text,line,changed));     /* no such sector */
    snprintf(changed,sizeof(changed),"0 %zu 0 0 1 1 0\n",east);assert(!parses_with(text,line,changed));          /* says nothing */
    snprintf(changed,sizeof(changed),"0 %zu 0 0 0 0 0\n",east);assert(!parses_with(text,line,changed));
    snprintf(changed,sizeof(changed),"0 %zu 8 -16 2 0.5 360\n",east);assert(!parses_with(text,line,changed));    /* out of range */
    snprintf(changed,sizeof(changed),"0 %zu 8 -16 2 512 30\n",east);assert(!parses_with(text,line,changed));
    snprintf(changed,sizeof(changed),"0 %zu 8 -16 2 nan 30\n",east);assert(!parses_with(text,line,changed));
    snprintf(changed,sizeof(changed),"0 %zu 8 -16 2 0.5\n",east);assert(!parses_with(text,line,changed));        /* a value short */
    snprintf(changed,sizeof(changed),"0 %zu 0 0 1 1 30\n",floor);assert(!parses_with(text,line,changed));        /* the floor twice */
    assert(!parses_with(text,"FACE_ALIGNMENT 3\n","FACE_ALIGNMENT 2\n")&&!parses_with(text,"FACE_ALIGNMENT 3\n","FACE_ALIGNMENT 4\n"));
    assert(!parses_with(text,"FACE_ALIGNMENT 3\n","FACE_ALIGNMENT -1\n")&&!parses_with(text,"FACE_ALIGNMENT 3\n","FACE_ALIGNED 3\n"));
    free(text);text=NULL;

    /* A copy keeps it, and so does the compiler's map: shift, turn, scale. */
    assert(EditorSector_Clone(&copy,&m)&&same_alignment(&copy.sectors[0].faces[east],8,-16,2,0.5,30)&&same_alignment(&copy.sectors[2].faces[prop_top],0,0,1,-2,-90));
    EditorSector_Free(&copy);
    assert(EditorSector_Compile(&m,&compiled,error,sizeof(error)));assert_brush_planes_usable(&compiled);
    const size_t east_sides=count_mappings(&compiled,"stone1 8 -16 30 2 0.5"),floor_sides=count_mappings(&compiled,"stone1 0 0 30 1 1"),top_sides=count_mappings(&compiled,"stone1 0 0 -90 1 -2");
    assert(east_sides&&floor_sides&&top_sides&&east_sides+floor_sides+top_sides+
        count_mappings(&compiled,"stone1 0 0 0 1 1")+count_mappings(&compiled,"skip 0 0 0 1 1")==faces);
    /* The prop's one aligned face is one side of its one brush. */
    assert(top_sides==1);
    EditorMap_Free(&compiled);

    /* Both pieces of a face cut by the knife keep the whole's. (An opening
     * cutting one up is in the portal tests.) */
    const double cut_a[]={64,0,0},cut_b[]={64,128,0};
    const size_t before=m.sectors[0].num_faces;
    assert(EditorSector_CutFace(&m,0,floor,cut_a,cut_b,error,sizeof(error))&&m.sectors[0].num_faces==before+1);
    assert(same_alignment(&m.sectors[0].faces[floor],0,0,1,1,30)&&same_alignment(&m.sectors[0].faces[before],0,0,1,1,30));
    /* A duplicated prop is aligned as its original. */
    const double offset[]={32,0,0};size_t duplicate=0;
    assert(EditorSector_DuplicateProp(&m,2,offset,&duplicate,error,sizeof(error))&&same_alignment(&m.sectors[duplicate].faces[prop_top],0,0,1,-2,-90));
    assert(EditorSector_Validate(&m,error,sizeof(error)));
    /* A document with a bad alignment in it is not valid. */
    m.sectors[0].faces[floor].alignment.scale[1]=1e9;assert(!EditorSector_Validate(&m,error,sizeof(error))&&strstr(error,"alignment"));
    m.sectors[0].faces[floor].alignment.scale[1]=0;assert(EditorSector_Validate(&m,error,sizeof(error)));
    m.sectors[0].faces[floor].alignment.rotation=NAN;assert(!EditorSector_Validate(&m,error,sizeof(error))&&strstr(error,"alignment"));
    m.sectors[0].faces[floor].alignment.rotation=0;assert(EditorSector_Validate(&m,error,sizeof(error)));
    EditorSector_Free(&m);
}
/* A face may give a multiple of its material's light. It belongs to the
 * face as the alignment does, and a document without any says nothing of it. */
static void test_emission(void)
{
    char error[256]={0},*text=NULL,*again=NULL;size_t length=0,again_length=0;editor_sector_map_t m={0},copy={0};
    const double lo[]={0,0,0},hi[]={128,128,128};
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    const size_t ceiling=face_on(&m,0,2,128),east=face_on(&m,0,0,128),floor=face_on(&m,0,2,0);
    for(size_t f=0;f<m.sectors[0].num_faces;++f)assert(EditorSector_FaceEmission(&m.sectors[0].faces[f])==1);
    assert(EditorSector_Serialize(&m,&text,&length)&&!strstr(text,"FACE_EMISSION"));free(text);text=NULL;
    /* Alone it does not make a face an aligned one, nor does it move the picture. */
    const editor_sector_alignment_t bright={{0,0},{1,1},0,4},laid={{8,-16},{2,0.5},30,0.5};
    editor_sector_alignment_t got;
    assert(EditorSector_SetFaceAlignment(&m,0,ceiling,&bright,error,sizeof(error))&&EditorSector_FaceEmission(&m.sectors[0].faces[ceiling])==4);
    assert(!EditorSector_FaceAlignment(&m.sectors[0].faces[ceiling],&got)&&got.emission==4&&got.scale[0]==1&&got.shift[0]==0);
    assert(EditorSector_SetFaceAlignment(&m,0,east,&laid,error,sizeof(error))&&EditorSector_FaceEmission(&m.sectors[0].faces[east])==0.5);
    assert(same_alignment(&m.sectors[0].faces[east],8,-16,2,0.5,30));
    /* Read without one, it is 1. */
    assert(EditorSector_FaceAlignment(&m.sectors[0].faces[floor],&got)==false&&got.emission==1);
    /* What cannot be used changes nothing, and says why. */
    const double wrong[]={EDITOR_SECTOR_EMISSION_MIN/2,EDITOR_SECTOR_EMISSION_MAX*2,-1,NAN,INFINITY};
    for(size_t i=0;i<sizeof(wrong)/sizeof(wrong[0]);++i){editor_sector_alignment_t bad=bright;bad.emission=wrong[i];error[0]=0;
        assert(!EditorSector_SetFaceAlignment(&m,0,ceiling,&bad,error,sizeof(error))&&strstr(error,"Emission")&&EditorSector_FaceEmission(&m.sectors[0].faces[ceiling])==4);}
    const editor_sector_alignment_t edges[]={{{0,0},{1,1},0,EDITOR_SECTOR_EMISSION_MIN},{{0,0},{1,1},0,EDITOR_SECTOR_EMISSION_MAX}};
    for(size_t i=0;i<2;++i)assert(EditorSector_SetFaceAlignment(&m,0,floor,&edges[i],error,sizeof(error))&&EditorSector_FaceEmission(&m.sectors[0].faces[floor])==edges[i].emission);
    const editor_sector_alignment_t none={{0,0},{1,1},0,1};
    assert(EditorSector_SetFaceAlignment(&m,0,floor,&none,error,sizeof(error))&&EditorSector_FaceEmission(&m.sectors[0].faces[floor])==1);
    assert(EditorSector_Validate(&m,error,sizeof(error)));

    /* The document lists the faces that give another multiple, after the alignment, and reads back the same. */
    char line[96];
    assert(EditorSector_Serialize(&m,&text,&length)&&strstr(text,"FACE_EMISSION 2\n")&&strstr(text,"FACE_ALIGNMENT 1\n"));
    snprintf(line,sizeof(line),"\n0 %zu 4\n",ceiling);assert(strstr(text,line));
    snprintf(line,sizeof(line),"\n0 %zu 0.5\n",east);assert(strstr(text,line));
    assert(strstr(text,"FACE_EMISSION")>strstr(text,"FACE_ALIGNMENT")&&strstr(text,"FACE_EMISSION")<strstr(text,"ENTITIES"));
    assert(EditorSector_Parse(&copy,text,length,error,sizeof(error)));
    assert(EditorSector_FaceEmission(&copy.sectors[0].faces[ceiling])==4&&EditorSector_FaceEmission(&copy.sectors[0].faces[east])==0.5&&EditorSector_FaceEmission(&copy.sectors[0].faces[floor])==1);
    assert(same_alignment(&copy.sectors[0].faces[east],8,-16,2,0.5,30)&&same_alignment(&copy.sectors[0].faces[ceiling],0,0,1,1,0));
    assert(EditorSector_Serialize(&copy,&again,&again_length)&&again_length==length&&!memcmp(text,again,length));free(again);again=NULL;
    EditorSector_Free(&copy);
    /* A list that is not what it says is refused. */
    char changed[96];snprintf(line,sizeof(line),"0 %zu 4\n",ceiling);
    snprintf(changed,sizeof(changed),"0 %zu 8\n",ceiling);assert(parses_with(text,line,changed));
    snprintf(changed,sizeof(changed),"0 %zu 1\n",ceiling);assert(!parses_with(text,line,changed));     /* says nothing */
    snprintf(changed,sizeof(changed),"0 %zu 0\n",ceiling);assert(!parses_with(text,line,changed));
    snprintf(changed,sizeof(changed),"0 %zu 512\n",ceiling);assert(!parses_with(text,line,changed));   /* out of range */
    snprintf(changed,sizeof(changed),"0 %zu -4\n",ceiling);assert(!parses_with(text,line,changed));
    snprintf(changed,sizeof(changed),"0 %zu nan\n",ceiling);assert(!parses_with(text,line,changed));
    snprintf(changed,sizeof(changed),"0 %zu 2\n",east);assert(!parses_with(text,line,changed));        /* the same face twice */
    snprintf(changed,sizeof(changed),"0 6 4\n");assert(!parses_with(text,line,changed));               /* no such face */
    snprintf(changed,sizeof(changed),"0 %zu\n",ceiling);assert(!parses_with(text,line,changed));        /* a value short */
    assert(!parses_with(text,"FACE_EMISSION 2\n","FACE_EMISSION 3\n")&&!parses_with(text,"FACE_EMISSION 2\n","FACE_EMISSION 1\n"));
    free(text);text=NULL;

    /* Copies and pieces keep it, as they keep the alignment. */
    assert(EditorSector_Clone(&copy,&m)&&EditorSector_FaceEmission(&copy.sectors[0].faces[ceiling])==4);EditorSector_Free(&copy);
    const double cut_a[]={64,0,128},cut_b[]={64,128,128};const size_t before=m.sectors[0].num_faces;
    assert(EditorSector_CutFace(&m,0,ceiling,cut_a,cut_b,error,sizeof(error))&&m.sectors[0].num_faces==before+1);
    assert(EditorSector_FaceEmission(&m.sectors[0].faces[ceiling])==4&&EditorSector_FaceEmission(&m.sectors[0].faces[before])==4);
    /* A document with a bad one in it is not valid. */
    m.sectors[0].faces[floor].alignment.emission=1e9;assert(!EditorSector_Validate(&m,error,sizeof(error))&&strstr(error,"alignment"));
    m.sectors[0].faces[floor].alignment.emission=-2;assert(!EditorSector_Validate(&m,error,sizeof(error)));
    m.sectors[0].faces[floor].alignment.emission=0;assert(EditorSector_Validate(&m,error,sizeof(error)));
    EditorSector_Free(&m);
}
/* A liquid fills the whole solid, so a world sector would leak; a prop is a
 * closed solid and can be one. */
static void test_liquid_material(void)
{
    char error[256]={0};editor_sector_map_t m={0};
    const double lo[]={0,0,0},hi[]={64,64,64},plo[]={128,0,0},phi[]={192,64,64};
    assert(EditorSector_Init(&m));size_t world=0,prop=0;
    assert(EditorSector_AddBoxOfType(&m,lo,hi,"stone1",EDITOR_SECTOR_WORLD,&world,error,sizeof(error)));
    assert(EditorSector_AddBoxOfType(&m,plo,phi,"stone1",EDITOR_SECTOR_PROP_STATIC,&prop,error,sizeof(error)));
    assert(!EditorSector_LiquidAllowed(&m,world,"liquids/*slime"));
    assert(EditorSector_LiquidAllowed(&m,prop,"liquids/*slime"));
    assert(EditorSector_LiquidAllowed(&m,world,"stone1"));
    assert(!EditorSector_SetFaceMaterial(&m,world,0,"liquids/*slime",error,sizeof(error))&&strstr(error,"prop"));
    assert(EditorSector_SetFaceMaterial(&m,prop,0,"liquids/*slime",error,sizeof(error)));
    assert(!strcmp(m.sectors[prop].faces[0].material,"liquids/*slime"));
    /* Creation follows the same rule, and a liquid sector may not become a
     * room later: the whole solid would fill and the map would leak. */
    assert(!EditorSector_AddBox(&m,lo,hi,"liquids/*water",NULL,error,sizeof(error))&&strstr(error,"prop"));
    assert(EditorSector_SetPropType(&m,prop,EDITOR_SECTOR_PROP_DYNAMIC,error,sizeof(error)));
    /* The '*' belongs to the last path part. */
    assert(!EditorSector_LiquidAllowed(&m,world,"liquids/*water"));
    assert(EditorSector_LiquidAllowed(&m,prop,"liquids/water"));
    EditorSector_Free(&m);
}
/* Moving an edge moves exactly its two endpoints, and together with a set
 * of vertices it moves each shared vertex once. */
static void test_move_edge(void)
{
    char error[256]={0};editor_sector_map_t m={0};
    const double lo[]={0,0,0},hi[]={64,64,64};
    assert(EditorSector_Init(&m));assert(EditorSector_AddBox(&m,lo,hi,"stone1",NULL,error,sizeof(error)));
    const editor_sector_face_t *f=&m.sectors[0].faces[0];
    assert(f->num_vertices>=2);
    const size_t a=f->vertices[0],b=f->vertices[1];
    double before_a[3],before_b[3];
    for(int k=0;k<3;++k){before_a[k]=m.vertices[a].position[k];before_b[k]=m.vertices[b].position[k];}
    double delta[3]={0,0,16};
    assert(EditorSector_MoveEdge(&m,0,0,0,delta,error,sizeof(error)));
    assert(m.vertices[a].position[2]==before_a[2]+16&&m.vertices[b].position[2]==before_b[2]+16);
    assert(EditorSector_Validate(&m,error,sizeof(error)));
    double back[3]={0,0,-16};
    size_t moved[2]={a,b};
    assert(EditorSector_MoveVertices(&m,moved,2,back,true,error,sizeof(error)));
    assert(m.vertices[a].position[2]==before_a[2]&&m.vertices[b].position[2]==before_b[2]);
    assert(EditorSector_Validate(&m,error,sizeof(error)));
    EditorSector_Free(&m);
}
static int count_class(const editor_map_t *map,const char *classname)
{
    int n=0;
    for(size_t e=0;e<map->num_entities;++e)
        if(EditorMap_GetProperty(&map->entities[e],"classname")&&!strcmp(EditorMap_GetProperty(&map->entities[e],"classname"),classname))++n;
    return n;
}
static const editor_map_entity_t *find_target(const editor_map_t *map,const char *name)
{
    for(size_t e=0;e<map->num_entities;++e){
        const char *target=EditorMap_GetProperty(&map->entities[e],"targetname");
        if(target&&!strcmp(target,name))return &map->entities[e];
    }
    return NULL;
}
static void test_referencable(void)
{
    char error[256]={0},name[EDITOR_MAP_REF_NAME],names[8][EDITOR_MAP_REF_NAME];
    editor_sector_map_t m={0},loaded={0},copy={0};
    editor_map_t compiled={0};
    const double lo[]={-128,-128,0},hi[]={128,128,128};
    const double a0[]={-80,-40,32},a1[]={-16,-8,80},b0[]={16,-40,32},b1[]={80,-8,80};
    const double out0[]={160,-32,0},out1[]={224,32,64};
    const double nudge[]={0,80,0};
    assert(EditorSector_Init(&m));
    expect_box(&m,lo,hi);
    assert(EditorSector_AddBoxOfType(&m,a0,a1,"stone1",EDITOR_SECTOR_PROP_STATIC,NULL,error,sizeof error));
    assert(EditorSector_AddBoxOfType(&m,b0,b1,"stone1",EDITOR_SECTOR_PROP_STATIC,NULL,error,sizeof error));
    assert(EditorSector_AddBoxOfType(&m,out0,out1,"stone1",EDITOR_SECTOR_PROP_STATIC,NULL,error,sizeof error));
    const size_t world[]={0},one[]={1},other[]={2},both[]={2,1},outside[]={3};
    assert(!EditorSector_MakeReferencable(&m,world,1,name,sizeof name,error,sizeof error));
    assert(strstr(error,"world room")&&!m.sectors[0].ref[0]&&!m.sectors[1].ref[0]);
    assert(EditorSector_MakeReferencable(&m,one,1,name,sizeof name,error,sizeof error)&&!strcmp(name,"brush"));
    assert(!strcmp(m.sectors[1].ref,"brush")&&!m.sectors[2].ref[0]);
    assert(EditorSector_MakeReferencable(&m,one,1,name,sizeof name,error,sizeof error)&&!strcmp(name,"brush"));
    size_t light;assert(EditorMap_AddEntity(&m.entities,"light",&light));
    assert(EditorMap_SetProperty(&m.entities.entities[light],"targetname","brush2"));
    assert(EditorSector_MakeReferencable(&m,other,1,name,sizeof name,error,sizeof error)&&!strcmp(name,"brush3"));
    assert(EditorSector_MakeReferencable(&m,both,2,name,sizeof name,error,sizeof error)&&!strcmp(name,"group"));
    assert(!strcmp(m.sectors[1].ref,"group")&&!strcmp(m.sectors[2].ref,"group")&&!m.sectors[3].ref[0]);
    assert(EditorSector_MakeReferencable(&m,outside,1,name,sizeof name,error,sizeof error)&&!strcmp(name,"brush"));
    assert(EditorSector_SetPropType(&m,3,EDITOR_SECTOR_WORLD,error,sizeof error)&&!m.sectors[3].ref[0]);
    assert(EditorSector_BrushRefs(&m,names,8)==2&&!strcmp(names[0],"worldspawn")&&!strcmp(names[1],"group"));
    char *text=NULL;size_t length=0;
    assert(EditorSector_Serialize(&m,&text,&length)&&strstr(text,"SECTOR_REFS\n-\ngroup\ngroup\n-\n"));
    assert(EditorSector_Parse(&loaded,text,length,error,sizeof error));free(text);
    assert(!loaded.sectors[0].ref[0]&&!strcmp(loaded.sectors[1].ref,"group")&&!strcmp(loaded.sectors[2].ref,"group")&&!loaded.sectors[3].ref[0]);
    assert(EditorSector_Clone(&copy,&loaded)&&!strcmp(copy.sectors[1].ref,"group"));
    size_t dup=0;
    assert(EditorSector_DuplicateProp(&copy,1,nudge,&dup,error,sizeof error));
    assert(!copy.sectors[dup].ref[0]&&!strcmp(copy.sectors[1].ref,"group"));
    EditorSector_Free(&copy);
    size_t corner=loaded.sectors[1].faces[0].vertices[0];
    double moved[3];memcpy(moved,loaded.vertices[corner].position,sizeof moved);moved[0]+=4;
    if(!EditorSector_SetVertex(&loaded,corner,moved,error,sizeof error)){fprintf(stderr,"referencable vertex: %s\n",error);abort();}
    assert(!strcmp(loaded.sectors[1].ref,"group")&&!strcmp(loaded.sectors[2].ref,"group"));
    if(!EditorSector_Compile(&loaded,&compiled,error,sizeof error)){fprintf(stderr,"referencable compile: %s\n",error);abort();}
    const editor_map_entity_t *wall=find_target(&compiled,"group");
    assert(wall&&!strcmp(EditorMap_GetProperty(wall,"classname"),"func_wall")&&wall->num_brushes>=2);
    assert(count_class(&compiled,"func_wall")==1);
    EditorMap_Free(&compiled);EditorSector_Free(&loaded);EditorSector_Free(&m);

    assert(EditorSector_Init(&m));
    expect_box(&m,lo,hi);
    assert(EditorSector_AddBoxOfType(&m,a0,a1,"stone1",EDITOR_SECTOR_PROP_STATIC,NULL,error,sizeof error));
    assert(EditorSector_SetPropCollisionEnabled(&m,1,false,error,sizeof error));
    assert(EditorSector_MakeReferencable(&m,one,1,name,sizeof name,error,sizeof error));
    if(!EditorSector_Compile(&m,&compiled,error,sizeof error)){fprintf(stderr,"illusionary compile: %s\n",error);abort();}
    wall=find_target(&compiled,name);
    assert(wall&&!strcmp(EditorMap_GetProperty(wall,"classname"),"func_illusionary")&&wall->num_brushes>=1);
    assert(count_class(&compiled,"func_wall")==0);
    EditorMap_Free(&compiled);EditorSector_Free(&m);
}
int main(int argc,char **argv)
{
    test_alignment();
    test_emission();
    test_no_shell_extrusion();
    test_material_names();
    test_liquid_material();
    test_move_edge();
    test_merge_rooms();
    test_translate_many();
    test_remove_many();
    test_static_model_points();
    test_light_color_points();
    test_point_open_world();
    test_duplicate_prop();
    test_sector_props();
    test_referencable();
    test_static_collision();
    test_coincident_vertex_edit();
    test_merge_vertices();
    test_multi_merge_vertices();
    test_sharp_edges();
    test_knife();
    char error[256]={0};editor_sector_map_t m={0},copy={0};editor_map_t compiled={0};
    assert(EditorSector_Init(&m));
    const double lo[]={-128,-128,0}, hi[]={128,128,128}, up_lo[]={-128,-128,128}, up_hi[]={128,128,256};
    expect_box(&m,lo,hi);expect_box(&m,up_lo,up_hi);
    assert(EditorSector_LinkPortal(&m,0,5,1,4,error,sizeof(error)));
    assert(m.sectors[0].faces[5].portal_sector==1&&m.sectors[1].faces[4].portal_sector==0);
    for(size_t i=0;i<m.num_vertices;++i)m.vertices[i].position[2]+=m.vertices[i].position[0]*0.5+m.vertices[i].position[1]*0.25;
    if(!EditorSector_Validate(&m,error,sizeof(error))){fprintf(stderr,"sloped stacked sectors: %s\n",error);return 1;}
    for(size_t s=0;s<m.num_sectors;++s)for(size_t f=0;f<m.sectors[s].num_faces;++f){
        size_t n=EditorSector_TriangulateFace(&m,s,f,NULL,0),triangles[256][3];
        assert(n==2&&EditorSector_TriangulateFace(&m,s,f,triangles,256)==2);
        assert(!EditorSector_TriangulateFace(&m,s,f,triangles,1));
    }
    assert(EditorMap_SetProperty(&m.entities.entities[0],"message","sector source round trip"));
    size_t player;assert(EditorMap_AddEntity(&m.entities,"info_player_start",&player));assert(EditorMap_SetProperty(&m.entities.entities[player],"origin","0 0 32"));
    size_t light;assert(EditorMap_AddEntity(&m.entities,"light",&light));assert(EditorMap_SetProperty(&m.entities.entities[light],"origin","0 0 80"));assert(EditorMap_SetProperty(&m.entities.entities[light],"light","400"));
    if(argc==3)assert(EditorMap_SetProperty(&m.entities.entities[0],"wad",argv[2]));
    char *text=NULL;size_t len=0;assert(EditorSector_Serialize(&m,&text,&len));assert(EditorSector_IsFormat(text,len));
    assert(EditorSector_Parse(&copy,text,len,error,sizeof(error)));assert(!strcmp(EditorMap_GetProperty(&copy.entities.entities[0],"message"),"sector source round trip"));
    assert(copy.num_sectors==2&&copy.sectors[0].faces[5].portal_sector==1);
    assert(!EditorSector_Parse(&copy,text,len-1,error,sizeof(error)));assert(copy.num_sectors==2);free(text);
    /* Warping a shared portal corner triangulates both sides identically and
       preserves a traversable, reciprocal portal rather than flattening it. */
    size_t portal_vertex=copy.sectors[0].faces[5].vertices[0];double raised[3];
    memcpy(raised,copy.vertices[portal_vertex].position,sizeof(raised));raised[2]+=16;
    assert(EditorSector_SetVertex(&copy,portal_vertex,raised,error,sizeof(error)));
    size_t portals=0;for(size_t s=0;s<copy.num_sectors;++s)for(size_t f=0;f<copy.sectors[s].num_faces;++f)
        if(copy.sectors[s].faces[f].portal_sector!=EDITOR_SECTOR_NO_PORTAL){assert(copy.sectors[s].faces[f].num_vertices==3);++portals;}
    assert(portals==4&&EditorSector_Validate(&copy,error,sizeof(error)));
    assert(EditorSector_Serialize(&copy,&text,&len));assert(EditorSector_Parse(&m,text,len,error,sizeof(error)));free(text);
    assert(EditorSector_Compile(&copy,&compiled,error,sizeof(error)));assert(compiled.entities[0].num_brushes>0);assert_brush_planes_usable(&compiled);
    if(argc==3){assert(EditorMap_Serialize(&compiled,&text,&len));FILE *f=fopen(argv[1],"wb");assert(f);assert(fwrite(text,1,len,f)==len);assert(!fclose(f));free(text);}
    EditorMap_Free(&compiled);EditorSector_Free(&copy);EditorSector_Free(&m);

    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    double huge[]={1.0e100,0,0};
    assert(!EditorSector_SetVertex(&m,7,huge,error,sizeof(error))&&*error);
    assert(m.vertices[7].position[2]==128);
    const double nested_lo[]={-64,-64,16},nested_hi[]={64,64,112};expect_overlap_rejected(&m,nested_lo,nested_hi);
    const double overlap_lo[]={120,-64,0},overlap_hi[]={200,64,128};expect_overlap_rejected(&m,overlap_lo,overlap_hi);
    const double cross_lo[]={-256,-8,32},cross_hi[]={256,8,96};expect_overlap_rejected(&m,cross_lo,cross_hi);
    const double touch_lo[]={128,-128,0},touch_hi[]={256,128,128};expect_box(&m,touch_lo,touch_hi);
    assert(EditorSector_LinkPortal(&m,0,1,1,0,error,sizeof(error)));
    assert(EditorSector_UnlinkPortal(&m,0,1,error,sizeof(error)));
    assert(EditorSector_Remove(&m,1,error,sizeof(error)));
    double invalid_corner[]={-200,-200,-300};
    assert(!EditorSector_SetVertex(&m,7,invalid_corner,error,sizeof(error)));
    assert(strstr(error,"self-intersect")&&m.sectors[0].num_faces==6&&m.vertices[7].position[2]==128);
    double corner[]={128,128,160};assert(EditorSector_SetVertex(&m,7,corner,error,sizeof(error)));
    assert(m.sectors[0].num_faces==9);assert(EditorSector_Validate(&m,error,sizeof(error)));
    assert(EditorSector_Compile(&m,&compiled,error,sizeof(error)));assert_brush_planes_usable(&compiled);EditorMap_Free(&compiled);EditorSector_Free(&m);
    assert(EditorSector_Init(&m));
    const double far_lo[]={100000,0,0},far_hi[]={100128,128,128};expect_box(&m,far_lo,far_hi);
    assert(EditorSector_Compile(&m,&compiled,error,sizeof(error)));assert_brush_planes_usable(&compiled);EditorMap_Free(&compiled);
    if(argc==4&&!strcmp(argv[3],"far")){
        assert(EditorMap_SetProperty(&m.entities.entities[0],"wad",argv[2]));
        size_t p,l;assert(EditorMap_AddEntity(&m.entities,"info_player_start",&p));assert(EditorMap_SetProperty(&m.entities.entities[p],"origin","100064 64 32"));
        assert(EditorMap_AddEntity(&m.entities,"light",&l));assert(EditorMap_SetProperty(&m.entities.entities[l],"origin","100064 64 80"));assert(EditorMap_SetProperty(&m.entities.entities[l],"light","400"));
        assert(EditorSector_Compile(&m,&compiled,error,sizeof(error)));assert(EditorMap_Serialize(&compiled,&text,&len));
        FILE *f=fopen(argv[1],"wb");assert(f);assert(fwrite(text,1,len,f)==len);assert(!fclose(f));free(text);EditorMap_Free(&compiled);
    }
    EditorSector_Free(&m);
    assert(EditorSector_Init(&m));const double beyond_lo[]={1100000,0,0},beyond_hi[]={1100128,128,128};expect_box(&m,beyond_lo,beyond_hi);
    assert(!EditorSector_Compile(&m,&compiled,error,sizeof(error))&&strstr(error,"winding range"));EditorSector_Free(&m);
    assert(EditorSector_Init(&m));expect_box(&m,lo,hi);
    size_t swap=m.sectors[0].faces[5].vertices[1];m.sectors[0].faces[5].vertices[1]=m.sectors[0].faces[5].vertices[2];m.sectors[0].faces[5].vertices[2]=swap;
    assert(!EditorSector_Validate(&m,error,sizeof(error)));assert(*error);EditorSector_Free(&m);
    make_concave_stack(&m);
    assert(EditorSector_Compile(&m,&compiled,error,sizeof(error)));
    if(argc==4&&!strcmp(argv[3],"concave")){
        assert(EditorMap_SetProperty(&m.entities.entities[0],"wad",argv[2]));EditorMap_Free(&compiled);
        assert(EditorSector_Compile(&m,&compiled,error,sizeof(error)));assert(EditorMap_Serialize(&compiled,&text,&len));
        FILE *f=fopen(argv[1],"wb");assert(f);assert(fwrite(text,1,len,f)==len);assert(!fclose(f));free(text);
    }
    EditorMap_Free(&compiled);EditorSector_Free(&m);
    puts("editor_sector_test: OK");return 0;
}
