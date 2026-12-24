// Linked only into HOME. Never take all of the shared applet pool.
// Retain the known 128 MiB allocation if the query fails or headroom is low.
#include <switch.h>

void __libnx_initheap(void) {
    extern char *fake_heap_start, *fake_heap_end;
    if (envHasHeapOverride()) {
        fake_heap_start = envGetHeapOverrideAddr();
        fake_heap_end = fake_heap_start + envGetHeapOverrideSize();
        return;
    }
    const size_t mib = 1024u * 1024u;
    u64 total = 0, used = 0;
    size_t size = 128 * mib;
    if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        R_SUCCEEDED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0)) && total > used) {
        while (size < 192 * mib && total - used >= size + (16 + 96) * mib)
            size += 16 * mib;
    }
    void *address = NULL;
    while (R_FAILED(svcSetHeapSize(&address, size))) {
        if (size == 128 * mib)
            diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_HeapAllocFailed));
        size -= 16 * mib;
    }
    fake_heap_start = address;
    fake_heap_end = fake_heap_start + size;
}
