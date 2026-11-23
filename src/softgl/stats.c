/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Statistics: per frame and per state key, what the game asked to draw and what drawing it took. The front end and
 * the back end add to the row of the key a primitive is drawn with; at the end of each frame the rows are written as
 * CSV and emptied.
 *
 * SOFTGL_STATS (read at the first softgl_create) names the CSV file: a header line, then one row per frame per state
 * key, the frame number first, in the order the keys first appeared in the frame. "<name>.textures.csv" gets one row
 * per texture object, written when a context is destroyed and when the program ends. The columns are described in
 * scripts/measure/gl-stats.py, which summarises the file.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sgl_internal.h"

typedef struct sgl_stats {
    sgl_stats_row *rows;    /* open addressing on the key */
    unsigned char *used;
    int cap, count;
    int *order;             /* the slots in use, in the order their keys first appeared */
    /* the rows last looked up for one draw state, per kind of primitive and outline */
    unsigned cache_version;
    sgl_stats_row *cache[SGL_PRIM_KINDS][2];
} sgl_stats;

static FILE *csv;               /* SOFTGL_STATS, shared by every context */
static char *tex_path;          /* its ".textures.csv" */
static unsigned long frame_no;  /* frames counted from 0 across contexts */
static int env_read;
static struct softgl_context *live; /* the latest context with statistics, for the exit handler */

static const char *const prim_names[SGL_PRIM_KINDS] = {"tri", "line", "point", "clear"};
static const char *const env_names[] = {"-", "modulate", "decal", "replace"};
static const char *const blend_names[] = {
    "off", "zero", "one", "src_color", "one_minus_src_color", "src_alpha", "one_minus_src_alpha", "dst_alpha",
    "one_minus_dst_alpha", "dst_color", "one_minus_dst_color", "src_alpha_saturate"};
static const char *const cull_names[] = {"off", "back", "front", "both"};
static const char *const mode_names[] = {"-", "fill", "line"};

int sgl_stats_bucket(float area)
{
    if (area < 1.0f) return 0;
    if (area < 4.0f) return 1;
    if (area < 16.0f) return 2;
    if (area < 64.0f) return 3;
    if (area < 256.0f) return 4;
    if (area < 1024.0f) return 5;
    return 6;
}

/* ---- the table ------------------------------------------------------------------------------------------------- */

static unsigned key_hash(const sgl_key *k)
{
    const unsigned char *p = (const unsigned char *) k;
    unsigned h = 2166136261u;
    size_t i;
    for (i = 0; i < sizeof(*k); i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static int table_init(sgl_stats *s, int cap)
{
    s->rows = (sgl_stats_row *) calloc((size_t) cap, sizeof(sgl_stats_row));
    s->used = (unsigned char *) calloc((size_t) cap, 1);
    s->order = (int *) malloc((size_t) cap * sizeof(int));
    if (!s->rows || !s->used || !s->order) {
        free(s->rows);
        free(s->used);
        free(s->order);
        return 0;
    }
    s->cap = cap;
    s->count = 0;
    return 1;
}

static int find_slot(const sgl_stats *s, const sgl_key *k)
{
    int i = (int) (key_hash(k) & (unsigned) (s->cap - 1));
    while (s->used[i] && memcmp(&s->rows[i].key, k, sizeof(*k)) != 0)
        i = (i + 1) & (s->cap - 1);
    return i;
}

/* Doubles the table, keeping the rows and their order */
static int grow(sgl_stats *s)
{
    sgl_stats old = *s;
    int k;
    if (!table_init(s, old.cap * 2)) {
        *s = old;
        return 0;
    }
    for (k = 0; k < old.count; k++) {
        const sgl_stats_row *r = &old.rows[old.order[k]];
        int i = find_slot(s, &r->key);
        s->rows[i] = *r;
        s->used[i] = 1;
        s->order[s->count++] = i;
    }
    free(old.rows);
    free(old.used);
    free(old.order);
    memset(s->cache, 0, sizeof(s->cache));
    return 1;
}

static sgl_stats_row *row_of_key(sgl_stats *s, const sgl_key *k)
{
    int i = find_slot(s, k);
    if (s->used[i])
        return &s->rows[i];
    if ((s->count + 1) * 2 > s->cap) {
        if (!grow(s))
            return NULL;
        i = find_slot(s, k);
    }
    memset(&s->rows[i], 0, sizeof(sgl_stats_row));
    s->rows[i].key = *k;
    s->used[i] = 1;
    s->order[s->count++] = i;
    return &s->rows[i];
}

sgl_stats_row *sgl_stats_row_for(const struct softgl_context *c, const sgl_draw_state *st, int prim, int outline)
{
    sgl_stats *s = c->stats;
    sgl_stats_row *row;
    sgl_key k;
    if (s->cache_version != st->version) {
        memset(s->cache, 0, sizeof(s->cache));
        s->cache_version = st->version;
    }
    row = s->cache[prim][outline != 0];
    if (row)
        return row;
    k = st->key;
    k.prim = (unsigned char) prim;
    if (prim == SGL_PRIM_TRI) {
        k.poly_mode = SGL_PM_FILL;
    } else {
        /* lines and points have no polygon state; points no shading either */
        k.cull = SGL_CULL_OFF;
        k.flags &= (unsigned char) ~SGL_KF_OFFSET;
        if (prim == SGL_PRIM_POINT)
            k.flags &= (unsigned char) ~SGL_KF_SMOOTH;
        k.offset_factor = 0.0f;
        k.offset_units = 0.0f;
        k.poly_mode = outline ? SGL_PM_LINE : SGL_PM_NONE;
    }
    row = row_of_key(s, &k);
    s->cache[prim][outline != 0] = row;
    return row;
}

sgl_stats_row *sgl_stats_clear_row(struct softgl_context *c, int buffers)
{
    sgl_key k;
    memset(&k, 0, sizeof(k));
    k.prim = SGL_PRIM_CLEAR;
    k.buffers = (unsigned char) buffers;
    k.vp[2] = c->width;
    k.vp[3] = c->height;
    return row_of_key(c->stats, &k);
}

/* ---- output ---------------------------------------------------------------------------------------------------- */

static void write_header(FILE *f)
{
    int b;
    fputs("frame,prim,vp_x,vp_y,vp_w,vp_h,tex,env,tex_alpha,blend,depth_test,depth_write,lighting,shade,fog,offset,"
          "cull,poly_mode,buffers,draws,verts,prims,tri_outside,tri_culled,tri_clipped,tri_empty,tri_drawn,px,rows,"
          "px_cut,z_tested,z_passed",
          f);
    for (b = 0; b < SGL_HIST_BUCKETS; b++)
        fprintf(f, ",h%d_tris,h%d_px", b, b);
    fputs(",lines,line_px,points,point_px\n", f);
}

static void write_row(FILE *f, unsigned long frame, const sgl_stats_row *r)
{
    const sgl_key *k = &r->key;
    char blend[48], offset[48], buffers[32];
    int b, clear = k->prim == SGL_PRIM_CLEAR;
    if (clear)
        strcpy(blend, "-");
    else if (k->blend_src == SGL_BF_OFF)
        strcpy(blend, "off");
    else
        sprintf(blend, "%s/%s", blend_names[k->blend_src], blend_names[k->blend_dst]);
    if (k->flags & SGL_KF_OFFSET)
        sprintf(offset, "%g/%g", k->offset_factor, k->offset_units);
    else
        strcpy(offset, k->prim == SGL_PRIM_TRI ? "off" : "-");
    buffers[0] = 0;
    if (k->buffers & SGL_BUF_COLOR)
        strcat(buffers, "color");
    if (k->buffers & SGL_BUF_DEPTH)
        strcat(buffers, buffers[0] ? "+depth" : "depth");
    if (k->buffers & SGL_BUF_STENCIL)
        strcat(buffers, buffers[0] ? "+stencil" : "stencil");
    if (!buffers[0])
        strcpy(buffers, "-");
    fprintf(f, "%lu,%s,%d,%d,%d,%d,%u,%s,%d,%s,%d,%d,%d,%s,%d,%s,%s,%s,%s", frame, prim_names[k->prim], k->vp[0],
            k->vp[1], k->vp[2], k->vp[3], k->tex, env_names[k->env], k->tex_alpha, blend,
            (k->flags & SGL_KF_DEPTH_TEST) != 0, (k->flags & SGL_KF_DEPTH_WRITE) != 0,
            (k->flags & SGL_KF_LIGHTING) != 0,
            clear || k->prim == SGL_PRIM_POINT ? "-" : (k->flags & SGL_KF_SMOOTH) ? "smooth" : "flat",
            (k->flags & SGL_KF_FOG) != 0, offset, k->prim == SGL_PRIM_TRI ? cull_names[k->cull] : "-",
            mode_names[k->poly_mode], buffers);
    fprintf(f, ",%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u", r->draws, r->verts, r->prims, r->tri_outside,
            r->tri_culled, r->tri_clipped, r->tri_empty, r->tri_drawn, r->px, r->rows, r->px_cut, r->z_tested,
            r->z_passed);
    for (b = 0; b < SGL_HIST_BUCKETS; b++)
        fprintf(f, ",%u,%u", r->hist_tris[b], r->hist_px[b]);
    fprintf(f, ",%u,%.1f,%u,%u\n", r->lines, r->line_px, r->points, r->point_px);
}

static const char *filter_name(GLenum f)
{
    switch (f) {
    case GL_NEAREST: return "nearest";
    case GL_LINEAR: return "linear";
    case SGL_NEAREST_MIPMAP_NEAREST: return "nearest_mipmap_nearest";
    case GL_LINEAR_MIPMAP_NEAREST: return "linear_mipmap_nearest";
    case SGL_NEAREST_MIPMAP_LINEAR: return "nearest_mipmap_linear";
    case GL_LINEAR_MIPMAP_LINEAR: return "linear_mipmap_linear";
    }
    return "?";
}

static const char *wrap_name(GLenum w)
{
    switch (w) {
    case GL_CLAMP: return "clamp";
    case GL_CLAMP_TO_EDGE: return "clamp_to_edge";
    case GL_REPEAT: return "repeat";
    }
    return "?";
}

typedef struct tex_list {
    const sgl_texture **t;
    int n, cap;
} tex_list;

static void collect(const sgl_texture *t, void *arg)
{
    tex_list *l = (tex_list *) arg;
    if (l->n < l->cap)
        l->t[l->n++] = t;
}

static int by_name(const void *a, const void *b)
{
    GLuint x = (*(const sgl_texture *const *) a)->name, y = (*(const sgl_texture *const *) b)->name;
    return x < y ? -1 : x > y;
}

/* One row per texture object of the context; the default texture only when an image was given to it */
static void write_textures(struct softgl_context *c)
{
    FILE *f;
    tex_list l;
    int i, k;
    if (!tex_path)
        return;
    l.cap = c->tex_count + 1;
    l.n = 0;
    l.t = (const sgl_texture **) malloc((size_t) l.cap * sizeof(*l.t));
    if (!l.t)
        return;
    sgl_textures_each(c, collect, &l);
    qsort((void *) l.t, (size_t) l.n, sizeof(*l.t), by_name);
    f = fopen(tex_path, "w");
    if (f) {
        fputs("id,width,height,levels,internal,has_alpha,min_filter,mag_filter,wrap_s,wrap_t,complete,uploads,"
              "texels\n",
              f);
        for (i = 0; i < l.n; i++) {
            sgl_texture *t = (sgl_texture *) l.t[i];
            int levels = 0;
            unsigned long texels = 0;
            if (t->name == 0 && !t->uploads)
                continue;
            for (k = 0; k < SGL_MAX_TEXTURE_LEVELS; k++) {
                if (t->level[k].texels) {
                    levels++;
                    texels += (unsigned long) t->level[k].w * (unsigned long) t->level[k].h;
                }
            }
            fprintf(f, "%u,%d,%d,%d,%s,%d,%s,%s,%s,%s,%d,%u,%lu\n", t->name, t->level[0].w, t->level[0].h, levels,
                    t->level[0].internal == GL_RGBA ? "rgba" : t->level[0].internal == GL_RGB ? "rgb" : "-",
                    t->has_alpha != 0, filter_name(t->min_filter), filter_name(t->mag_filter), wrap_name(t->wrap_s),
                    wrap_name(t->wrap_t), sgl_texture_complete(t), t->uploads, texels);
        }
        fclose(f);
    }
    free((void *) l.t);
}

static void flush_frame(struct softgl_context *c)
{
    sgl_stats *s = c->stats;
    int k;
    if (csv) {
        for (k = 0; k < s->count; k++)
            write_row(csv, frame_no, &s->rows[s->order[k]]);
        fflush(csv);
    }
    for (k = 0; k < s->count; k++)
        s->used[s->order[k]] = 0;
    s->count = 0;
    memset(s->cache, 0, sizeof(s->cache));
    frame_no++;
}

void sgl_stats_end_frame(struct softgl_context *c)
{
    flush_frame(c);
}

static void at_exit(void)
{
    if (live && live->stats) {
        if (live->stats->count)
            flush_frame(live);
        write_textures(live);
    }
    if (csv) {
        fclose(csv);
        csv = NULL;
    }
}

/* ---- set-up ---------------------------------------------------------------------------------------------------- */

void sgl_stats_attach(struct softgl_context *c, int force)
{
    sgl_stats *s;
    if (!env_read && !force) {
        const char *name = getenv("SOFTGL_STATS");
        env_read = 1;
        if (name && *name) {
            csv = fopen(name, "w");
            if (!csv) {
                fprintf(stderr, "[softgl] cannot write statistics to %s\n", name);
            } else {
                tex_path = (char *) malloc(strlen(name) + sizeof(".textures.csv"));
                if (tex_path) {
                    strcpy(tex_path, name);
                    strcat(tex_path, ".textures.csv");
                }
                write_header(csv);
                atexit(at_exit);
            }
        }
    }
    if (!csv && !force)
        return;
    s = (sgl_stats *) calloc(1, sizeof(*s));
    if (!s || !table_init(s, 64)) {
        free(s);
        return;
    }
    c->stats = s;
    if (!force)
        live = c;
}

void sgl_stats_detach(struct softgl_context *c)
{
    sgl_stats *s = c->stats;
    if (!s)
        return;
    if (s->count)
        flush_frame(c);
    if (live == c) {
        write_textures(c);
        live = NULL;
    }
    free(s->rows);
    free(s->used);
    free(s->order);
    free(s);
    c->stats = NULL;
}

/* ---- for the tests ---------------------------------------------------------------------------------------------- */

int sgl_stats_rows(const struct softgl_context *c)
{
    return c->stats ? c->stats->count : 0;
}

const sgl_stats_row *sgl_stats_row_at(const struct softgl_context *c, int i)
{
    return &c->stats->rows[c->stats->order[i]];
}

void sgl_stats_total(const struct softgl_context *c, sgl_stats_row *t)
{
    int i, b;
    memset(t, 0, sizeof(*t));
    for (i = 0; i < sgl_stats_rows(c); i++) {
        const sgl_stats_row *r = sgl_stats_row_at(c, i);
        if (r->key.prim == SGL_PRIM_CLEAR)
            continue;
        t->draws += r->draws;
        t->verts += r->verts;
        t->prims += r->prims;
        t->tri_outside += r->tri_outside;
        t->tri_culled += r->tri_culled;
        t->tri_clipped += r->tri_clipped;
        t->tri_empty += r->tri_empty;
        t->tri_drawn += r->tri_drawn;
        t->px += r->px;
        t->rows += r->rows;
        t->px_cut += r->px_cut;
        t->z_tested += r->z_tested;
        t->z_passed += r->z_passed;
        for (b = 0; b < SGL_HIST_BUCKETS; b++) {
            t->hist_tris[b] += r->hist_tris[b];
            t->hist_px[b] += r->hist_px[b];
        }
        t->lines += r->lines;
        t->line_px += r->line_px;
        t->points += r->points;
        t->point_px += r->point_px;
    }
}
