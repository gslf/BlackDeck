/* BlackDeck - filesystem helpers over virtual paths ("/sd", "/int").
 *
 * Apps see one tree: "/" lists the mounted volumes, "/sd/..." is the SD card
 * and "/int/..." the internal flash. hal_fs_real() translates a virtual path
 * to the real one of the platform (failing for a path it cannot map); the
 * functions here do the actual work with the C library. */
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "core/bd.h"
#include "hal/hal.h"

#define FS_MAX_ENTRIES 2000                  /* most entries fs_list() returns for one directory */
#define RM_MAX_DEPTH   12                    /* deepest directory nesting fs_remove() follows */
#define COPY_BUF_SIZE  8192
#define REAL_PATH_MAX  (PATH_MAX_BD + 64)    /* room for a virtual path plus the mount point prefix */

/* Is this the virtual root ("" or "/")? It is not a real directory. */
static bool is_root(const char *p)
{
    return !p[0] || (p[0] == '/' && !p[1]);
}

/* fopen() for a virtual path; `mode` as for fopen(). NULL if it cannot be opened. */
FILE *fs_open(const char *vpath, const char *mode)
{
    char rp[REAL_PATH_MAX];
    if (is_root(vpath) || !hal_fs_real(vpath, rp, sizeof rp))
        return NULL;
    return fopen(rp, mode);
}

/* qsort() order of a directory listing: directories first, then by name
 * ignoring case. */
static int ent_cmp(const void *a, const void *b)
{
    const fs_ent_t *x = a, *y = b;
    if (x->dir != y->dir)
        return x->dir ? -1 : 1;
    const unsigned char *s = (const unsigned char *)x->name, *t = (const unsigned char *)y->name;
    for (; *s && *t; s++, t++) {
        int d = tolower(*s) - tolower(*t);
        if (d)
            return d;
    }
    return (int)*s - (int)*t;
}

/* List a directory. *out receives a malloc'd, sorted array (to be freed by the
 * caller; it can be NULL when there are no entries, and is NULL on error) and
 * the return value is the number of entries, or -1 if the directory cannot be
 * read. At most
 * FS_MAX_ENTRIES are returned; names too long for fs_ent_t are left out. */
int fs_list(const char *vpath, fs_ent_t **out)
{
    *out = NULL;
    if (is_root(vpath)) {                     /* the root lists the mounted volumes */
        fs_ent_t *v = calloc(2, sizeof *v);
        int n = 0;
        if (!v)
            return -1;
        if (hal_sd_ok()) {
            strcpy(v[n].name, "sd");
            v[n++].dir = true;
        }
        if (hal_int_ok()) {
            strcpy(v[n].name, "int");
            v[n++].dir = true;
        }
        *out = v;
        return n;
    }

    char rp[REAL_PATH_MAX], fp[REAL_PATH_MAX + NAME_MAX_BD + 2];   /* directory; one entry in it */
    if (!hal_fs_real(vpath, rp, sizeof rp))
        return -1;
    DIR *d = opendir(rp);
    if (!d)
        return -1;
    int n = 0, cap = 0;                       /* entries used / allocated */
    fs_ent_t *v = NULL;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && n < FS_MAX_ENTRIES) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        if (strlen(de->d_name) >= NAME_MAX_BD)
            continue;                                         /* cannot address it safely */
        if (n == cap) {                       /* grow the array; on failure return what we have */
            int nc = cap ? cap * 2 : 32;
            fs_ent_t *nv = realloc(v, nc * sizeof *v);
            if (!nv)
                break;
            v = nv;
            cap = nc;
        }
        struct stat st;
        snprintf(fp, sizeof fp, "%s/%s", rp, de->d_name);
        memset(&v[n], 0, sizeof v[n]);
        strcpy(v[n].name, de->d_name);
        if (stat(fp, &st) == 0) {
            v[n].dir = S_ISDIR(st.st_mode);
            v[n].size = v[n].dir ? 0 : (uint32_t)st.st_size;
        }
        n++;
    }
    closedir(d);
    if (n > 1)
        qsort(v, n, sizeof *v, ent_cmp);
    *out = v;
    return n;
}

/* True if the path exists; *size (bytes) and *dir are filled in when not NULL. */
bool fs_stat(const char *vpath, uint32_t *size, bool *dir)
{
    char rp[REAL_PATH_MAX];
    struct stat st;
    if (is_root(vpath)) {
        if (size)
            *size = 0;
        if (dir)
            *dir = true;
        return true;
    }
    if (!hal_fs_real(vpath, rp, sizeof rp) || stat(rp, &st) != 0)
        return false;
    if (size)
        *size = (uint32_t)st.st_size;
    if (dir)
        *dir = S_ISDIR(st.st_mode);
    return true;
}

/* Delete the real path rp: a file, or a directory with everything in it.
 * `depth` is the current nesting level, limited to RM_MAX_DEPTH. */
static bool rm_real(const char *rp, int depth)
{
    struct stat st;
    if (stat(rp, &st) != 0)
        return false;
    if (!S_ISDIR(st.st_mode))
        return unlink(rp) == 0;
    if (depth > RM_MAX_DEPTH)
        return false;
    bool ok = true;
    for (;;) {                                /* reopen after each delete: FAT-safe */
        DIR *d = opendir(rp);
        if (!d)
            return false;
        struct dirent *de;
        char *child = NULL;                   /* full path of the first entry found, if any */
        while ((de = readdir(d)) != NULL) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
                continue;
            size_t n = strlen(rp) + strlen(de->d_name) + 2;
            child = malloc(n);
            if (child)
                snprintf(child, n, "%s/%s", rp, de->d_name);
            break;
        }
        closedir(d);
        if (!child)                           /* the directory is empty now */
            break;
        ok = rm_real(child, depth + 1);
        free(child);
        if (!ok)
            return false;
    }
    return rmdir(rp) == 0;
}

/* Delete a file or a whole directory tree. The root and the volumes
 * themselves cannot be removed. */
bool fs_remove(const char *vpath)
{
    char rp[REAL_PATH_MAX];
    if (is_root(vpath) || !strcmp(vpath, "/sd") || !strcmp(vpath, "/int"))
        return false;
    if (!hal_fs_real(vpath, rp, sizeof rp))
        return false;
    return rm_real(rp, 0);
}

/* Rename or move a file or directory. */
bool fs_rename(const char *from, const char *to)
{
    char a[REAL_PATH_MAX], b[REAL_PATH_MAX];
    if (!hal_fs_real(from, a, sizeof a) || !hal_fs_real(to, b, sizeof b))
        return false;
    return rename(a, b) == 0;
}

/* Create a directory. True if it exists when we are done, including when it
 * was there already. */
bool fs_mkdir(const char *vpath)
{
    char rp[REAL_PATH_MAX];
    struct stat st;
    if (!hal_fs_real(vpath, rp, sizeof rp))
        return false;
    if (stat(rp, &st) == 0)
        return S_ISDIR(st.st_mode);
    return mkdir(rp, 0775) == 0;
}

/* Copy a file. On any error the incomplete destination is deleted. */
bool fs_copy(const char *from, const char *to)
{
    if (!strcmp(from, to))
        return false;
    FILE *in = fs_open(from, "rb");
    if (!in)
        return false;
    FILE *out = fs_open(to, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    char *buf = malloc(COPY_BUF_SIZE);
    bool ok = buf != NULL;
    size_t n;
    while (ok && (n = fread(buf, 1, COPY_BUF_SIZE, in)) > 0)
        ok = fwrite(buf, 1, n, out) == n;
    if (ferror(in))
        ok = false;
    free(buf);
    fclose(in);
    if (fclose(out) != 0)
        ok = false;
    if (!ok)
        fs_remove(to);
    return ok;
}

/* Read a whole file into a malloc'd buffer with a NUL added at the end, so
 * text can be used as a C string. *len (may be NULL) gets the number of bytes
 * read. NULL if the file is missing, is a directory, is larger than `max`
 * bytes or there is no memory. */
char *fs_read_all(const char *vpath, size_t *len, size_t max)
{
    uint32_t sz;
    bool dir;
    if (!fs_stat(vpath, &sz, &dir) || dir || sz > max)
        return NULL;
    FILE *f = fs_open(vpath, "rb");
    if (!f)
        return NULL;
    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(buf, 1, sz, f);
    fclose(f);
    buf[n] = 0;
    if (len)
        *len = n;
    return buf;
}

/* Create or overwrite a file with `len` bytes. False if anything went wrong. */
bool fs_write_all(const char *vpath, const void *data, size_t len)
{
    FILE *f = fs_open(vpath, "wb");
    if (!f)
        return false;
    bool ok = len == 0 || fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0)
        ok = false;
    return ok;
}

/* Build the path of `name` inside `dir` into out (n bytes). */
void fs_join(char *out, size_t n, const char *dir, const char *name)
{
    if (is_root(dir))
        snprintf(out, n, "/%s", name);
    else
        snprintf(out, n, "%s/%s", dir, name);
}

/* The last component of a path (a pointer into `path`). */
const char *fs_base(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

/* The extension of a file name or path: lower case, without the dot. Returns
 * "" when there is none, for names starting with a dot (".config") and for
 * extensions of more than 7 characters. The result is in a static buffer,
 * overwritten by the next call. */
const char *fs_ext(const char *name)
{
    static char ext[8];
    const char *b = fs_base(name), *d = strrchr(b, '.');
    ext[0] = 0;
    if (!d || d == b || strlen(d + 1) >= sizeof ext)
        return ext;
    int i = 0;
    for (d++; *d; d++)
        ext[i++] = (char)tolower((unsigned char)*d);
    ext[i] = 0;
    return ext;
}

/* Where user files go by default: the SD card if there is one, else the internal flash. */
const char *fs_home(void)
{
    return hal_sd_ok() ? "/sd" : "/int";
}
