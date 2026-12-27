/* libjpeg's memory back end for DockAwesome (in place of jmemnobs.c): exec
   memory, because the decoder runs beside the dock and the C library's
   heap is not shared. No backing store: everything stays in memory. */
#include <exec/memory.h>
#include <proto/exec.h>
#undef GLOBAL /* exec/types.h has its own */
#define JPEG_INTERNALS
#include "jinclude.h"
#include "jpeglib.h"
#include "jmemsys.h"

GLOBAL(void *) jpeg_get_small(j_common_ptr cinfo, size_t size) { return AllocVec(size,MEMF_ANY); }
GLOBAL(void) jpeg_free_small(j_common_ptr cinfo, void *object, size_t size) { FreeVec(object); }
GLOBAL(void FAR *) jpeg_get_large(j_common_ptr cinfo, size_t size) { return AllocVec(size,MEMF_ANY); }
GLOBAL(void) jpeg_free_large(j_common_ptr cinfo, void FAR *object, size_t size) { FreeVec(object); }
GLOBAL(long) jpeg_mem_available(j_common_ptr cinfo, long min_needed, long max_needed, long allocated)
{
    return max_needed;
}
GLOBAL(void) jpeg_open_backing_store(j_common_ptr cinfo, backing_store_ptr info, long needed)
{
    ERREXIT(cinfo,JERR_NO_BACKING_STORE);
}
GLOBAL(long) jpeg_mem_init(j_common_ptr cinfo) { return 0; }
GLOBAL(void) jpeg_mem_term(j_common_ptr cinfo) { }
