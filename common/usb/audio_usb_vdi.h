/* asteroids: USB sound cards for HarmonyOS's audio HDI (audio_usb_vdi.c): the adapter "usb" of the audio policy. */
#ifndef AUDIO_USB_VDI_H
#define AUDIO_USB_VDI_H
#include "iaudio_manager_vdi.h"

/* The adapter's entry in GetAllAdapters: 0 or -ENOMEM. */
int usb_audio_describe(struct AudioAdapterDescriptorVdi *out);
int usb_audio_load(struct IAudioAdapterVdi **out);
/* -EBUSY while a stream is open, -ENOENT if the adapter isn't one of ours. */
int usb_audio_unload(struct IAudioAdapterVdi *adapter);
/* The audio policy's questions about a card (AUDIO_VDI_EXT_PARAM_KEY_USB_DEVICE), which it asks the primary adapter
 * before "usb" is loaded, and "usb" afterwards. */
int usb_audio_query(const char *condition, char *value, uint32_t len);
#endif
