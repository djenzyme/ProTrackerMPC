// What xDMS needs from Amiberry-Lite, on top of stdio
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
typedef uint8_t uae_u8;
typedef uint16_t uae_u16;
typedef uint32_t uae_u32;
typedef char TCHAR;
#define _T(x) x
#define xcalloc(T, N) static_cast<T *>(calloc(sizeof(T), N))
#define xmalloc(T, N) static_cast<T *>(malloc(sizeof(T) * (N)))
#define xfree free
#define au(x) (x)
struct zfile { FILE *f; };
static inline size_t zfile_fread(void *b, size_t s, size_t n, zfile *z) { return fread(b, s, n, z->f); }
static inline size_t zfile_fwrite(const void *b, size_t s, size_t n, zfile *z) { return fwrite(b, s, n, z->f); }
static inline int64_t zfile_fseek(zfile *z, int64_t o, int w) { return fseek(z->f, static_cast<long>(o), w); }
static inline int64_t zfile_ftell(zfile *z) { return ftell(z->f); }
static inline int64_t zfile_size(zfile *z) { const long p = ftell(z->f); fseek(z->f, 0, SEEK_END); const long n = ftell(z->f); fseek(z->f, p, SEEK_SET); return n; }
static inline zfile *zfile_fopen_empty(zfile *, const TCHAR *, uint64_t) { return nullptr; }
static inline void write_log(const char *, ...) {}
