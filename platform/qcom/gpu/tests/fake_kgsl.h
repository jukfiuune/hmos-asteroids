#include <stdint.h>
#define FAKE_CHIP_ID 0x44010000u        // Adreno 810
#define FAKE_RAM_PAGES 2921131          // gives the phone's heap, 8973713408 bytes (its log, SHENG_ALLOC heap_size)
extern struct fake_kgsl_stats {
    long imports; int64_t imported_bytes;   // dma-bufs mapped right now
    long submits;                           // command submissions so far
    long import_uses;                       // imports whose address a submission's commands named (each once a submission)
    long freed_in_use;                      // imports unmapped while such a submission was unfinished: the GPU would fault
    long waits;                             // waits for a timestamp that hadn't retired
} fake_kgsl;
extern int fake_kgsl_hold;                  // 1: submissions stay unfinished until fake_kgsl_retire or a wait
extern int fake_kgsl_refuse_event_free;     // 1: IOCTL_KGSL_GPUOBJ_FREE fails, as on a kernel without it
void fake_kgsl_retire(void);                // the GPU finishes everything submitted
