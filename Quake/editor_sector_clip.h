/* Convex clipping for the solid world compiler and sector props.
 * Included by editor_sector.c. */
#define SECTOR_CLIP_LIMIT 512u
#define SECTOR_CLIP_WORK_LIMIT 100000u
#define SECTOR_CLIP_EPS 1e-7

typedef struct { double (*p)[3]; size_t n; } sector_clip_face_t;
typedef struct { sector_clip_face_t *faces; size_t n; } sector_clip_poly_t;
typedef struct { double n[3], d; } sector_clip_plane_t;
typedef struct { sector_clip_poly_t *p; size_t n; } sector_clip_list_t;
static bool sector_clip_plane_add(sector_clip_plane_t **planes,size_t *count,const sector_clip_plane_t *plane) {
    for(size_t p=0;p<*count;++p){double same=0,opposite=0;for(int k=0;k<3;++k){same=fmax(same,fabs(plane->n[k]-(*planes)[p].n[k]));opposite=fmax(opposite,fabs(plane->n[k]+(*planes)[p].n[k]));}
        if((same<1e-12&&fabs(plane->d-(*planes)[p].d)<1e-7)||(opposite<1e-12&&fabs(plane->d+(*planes)[p].d)<1e-7))return true;}
    if(*count>=SECTOR_CLIP_LIMIT)return false;
    void *grown=realloc(*planes,(*count+1)*sizeof(**planes));if(!grown)return false;
    *planes=grown;(*planes)[(*count)++]=*plane;return true;
}
static bool sector_clip_plane_add_if_crossing(sector_clip_plane_t **planes,size_t *count,const sector_clip_plane_t *plane,const double lo[3],const double hi[3]) {
    double min=-plane->d,max=-plane->d;
    for(int k=0;k<3;++k){min+=plane->n[k]*(plane->n[k]>=0?lo[k]:hi[k]);max+=plane->n[k]*(plane->n[k]>=0?hi[k]:lo[k]);}
    if(min>=-SECTOR_CLIP_EPS||max<=SECTOR_CLIP_EPS)return true;
    return sector_clip_plane_add(planes,count,plane);
}
static void sector_clip_free(sector_clip_poly_t *p) {
    for(size_t i=0;i<p->n;++i)free(p->faces[i].p);
    free(p->faces);memset(p,0,sizeof(*p));
}
static void sector_clip_list_free(sector_clip_list_t *l) {
    for(size_t i=0;i<l->n;++i)sector_clip_free(&l->p[i]);
    free(l->p);memset(l,0,sizeof(*l));
}
static bool sector_clip_addface(sector_clip_poly_t *p,const double (*v)[3],size_t n) {
    if(n<3)return true;
    if(p->n>=256)return false;
    void *f=realloc(p->faces,(p->n+1)*sizeof(*p->faces));if(!f)return false;
    p->faces=f;p->faces[p->n].p=malloc(n*sizeof(*v));if(!p->faces[p->n].p)return false;
    memcpy(p->faces[p->n].p,v,n*sizeof(*v));p->faces[p->n++].n=n;return true;
}
static bool sector_clip_append(sector_clip_list_t *l,sector_clip_poly_t *p) {
    if(l->n>=SECTOR_CLIP_LIMIT)return false;
    void *q=realloc(l->p,(l->n+1)*sizeof(*l->p));if(!q)return false;
    l->p=q;l->p[l->n++]=*p;memset(p,0,sizeof(*p));return true;
}
static bool sector_clip_near(const double a[3],const double b[3]) {
    double d[3];sub3(a,b,d);return dot3(d,d)<1e-14;
}
/* Clip a convex polyhedron to side * (dot(normal,p)-dist) >= 0. */
static bool sector_clip_side(const sector_clip_poly_t *src,const sector_clip_plane_t *plane,int side,sector_clip_poly_t *dst) {
    double (*cap)[3]=NULL;size_t caps=0;
    for(size_t f=0;f<src->n;++f){const sector_clip_face_t *face=&src->faces[f];size_t n=0;
        double (*v)[3]=malloc((face->n*2+2)*sizeof(*v));if(!v)goto bad;
        for(size_t i=0;i<face->n;++i){const double *a=face->p[i],*b=face->p[(i+1)%face->n];
            double da=side*(dot3(plane->n,a)-plane->d),db=side*(dot3(plane->n,b)-plane->d);
            if(da>=-SECTOR_CLIP_EPS){if(!n||!sector_clip_near(v[n-1],a))memcpy(v[n++],a,sizeof(*v));}
            if((da>SECTOR_CLIP_EPS&&db< -SECTOR_CLIP_EPS)||(da< -SECTOR_CLIP_EPS&&db>SECTOR_CLIP_EPS)){
                double t=da/(da-db),q[3];for(int k=0;k<3;++k)q[k]=a[k]+t*(b[k]-a[k]);
                if(!n||!sector_clip_near(v[n-1],q))memcpy(v[n++],q,sizeof(q));
                bool have=false;for(size_t j=0;j<caps;++j)if(sector_clip_near(cap[j],q)){have=true;break;}
                if(!have){void *grown=realloc(cap,(caps+1)*sizeof(*cap));if(!grown){free(v);goto bad;}cap=grown;memcpy(cap[caps++],q,sizeof(q));}
            } else if(fabs(da)<=SECTOR_CLIP_EPS) {
                bool have=false;for(size_t j=0;j<caps;++j)if(sector_clip_near(cap[j],a)){have=true;break;}
                if(!have){void *grown=realloc(cap,(caps+1)*sizeof(*cap));if(!grown){free(v);goto bad;}cap=grown;memcpy(cap[caps++],a,sizeof(*cap));}
            }
        }
        if(n>1&&sector_clip_near(v[0],v[n-1]))--n;
        if(!sector_clip_addface(dst,(const double (*)[3])v,n)){free(v);goto bad;}free(v);
    }
    if(caps<3)goto bad;
    double center[3]={0},u[3],v[3],axis[3]={0};for(size_t i=0;i<caps;++i)for(int k=0;k<3;++k)center[k]+=cap[i][k]/caps;
    int smallest=0;for(int k=1;k<3;++k)if(fabs(plane->n[k])<fabs(plane->n[smallest]))smallest=k;axis[smallest]=1;
    cross3(axis,plane->n,u);double len=sqrt(dot3(u,u));for(int k=0;k<3;++k)u[k]/=len;
    cross3(plane->n,u,v);for(int k=0;k<3;++k)v[k]*=side; /* inward cap normal is side * normal */
    for(size_t i=1;i<caps;++i){double item[3];memcpy(item,cap[i],sizeof(item));double q[3];sub3(item,center,q);double angle=atan2(dot3(q,v),dot3(q,u));size_t j=i;
        while(j){sub3(cap[j-1],center,q);if(atan2(dot3(q,v),dot3(q,u))<=angle)break;memcpy(cap[j],cap[j-1],sizeof(item));--j;}memcpy(cap[j],item,sizeof(item));}
    if(!sector_clip_addface(dst,(const double (*)[3])cap,caps))goto bad;
    free(cap);return true;
bad:free(cap);sector_clip_free(dst);return false;
}
static bool sector_clip_split(const sector_clip_poly_t *p,const sector_clip_plane_t *plane,sector_clip_poly_t *plus,sector_clip_poly_t *minus) {
    return sector_clip_side(p,plane,1,plus)&&sector_clip_side(p,plane,-1,minus);
}
/* Remove points closer than this before a clipped cell becomes a brush.
 * QBSP heals edges below its own ON_EPSILON and can leave a face with only
 * two points, which it then refuses. Such points are clip roundoff, not
 * geometry; welding them keeps the cell while removing the needle face. */
#define SECTOR_CLIP_WELD 0.001
/* Pick the three points of a clipped face that span its plane best. The
 * first three points of a long clipped cap can be almost collinear; QBSP
 * rebuilds the plane from them, and a badly conditioned plane leaves the
 * expanded clip hull open toward the winding limit. A face whose best
 * triangle is still a sliver marks a degenerate cell, which is dropped.
 * 2e-6 is twice QBSP's normal epsilon, so the exported plane is always
 * usable after its own normalization. */
#define SECTOR_CLIP_FACE_SLIVER 1e-5
#define SECTOR_CLIP_MIN_CROSS 2e-6
static bool sector_clip_best_triangle(const sector_clip_face_t *src,size_t *bi,size_t *bj) {
    double best=0,best_cross=0;*bi=0;*bj=0;
    for(size_t i=1;i<src->n;++i)for(size_t j=i+1;j<src->n;++j){
        double a[3],b[3],cross[3];sub3(src->p[i],src->p[0],a);sub3(src->p[j],src->p[0],b);cross3(a,b,cross);
        double area=dot3(cross,cross),score=area/(dot3(a,a)*dot3(b,b)+1e-300);
        if(score>best){best=score;best_cross=area;*bi=i;*bj=j;}
    }
    return best>=SECTOR_CLIP_FACE_SLIVER*SECTOR_CLIP_FACE_SLIVER&&
        best_cross>SECTOR_CLIP_MIN_CROSS*SECTOR_CLIP_MIN_CROSS;
}
static bool sector_clip_weld_face(const sector_clip_face_t *src,double (*points)[3],sector_clip_face_t *out) {
    if(!src||!points||!out||src->n>SECTOR_CLIP_LIMIT)return false;
    size_t n=0;
    for(size_t i=0;i<src->n;++i){
        if(n){
            double d[3];sub3(src->p[i],points[n-1],d);
            if(dot3(d,d)<SECTOR_CLIP_WELD*SECTOR_CLIP_WELD)continue;
        }
        memcpy(points[n++],src->p[i],sizeof(points[0]));
    }
    while(n>1){
        double d[3];sub3(points[0],points[n-1],d);
        if(dot3(d,d)>=SECTOR_CLIP_WELD*SECTOR_CLIP_WELD)break;
        --n;
    }
    out->p=points;out->n=n;
    return n>=3;
}
