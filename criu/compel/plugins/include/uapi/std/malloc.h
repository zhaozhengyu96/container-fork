#ifndef COMPEL_PLUGIN_STD_MALLOC_H__
#define COMPEL_PLUGIN_STD_MALLOC_H__

extern int std_malloc_init(size_t size);
extern void std_malloc_destroy(void);
extern void *std_malloc(size_t n);
extern void *std_zalloc(size_t n);

#endif /* COMPEL_PLUGIN_STD_MALLOC_H__ */
