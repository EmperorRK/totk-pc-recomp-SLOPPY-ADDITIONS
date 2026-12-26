// The sound renderer as the rest of the port sees it.
#pragma once
#include "ipc.h"

void snd_service(IpcSession *s, const IpcRequest *rq, IpcResponse *rs);   // audren:u (snd_service.c), named in ipc.c's table
long snd_renderers_live(void);

// The names of the playback devices, for the Sound tab of the menu and TOTK_AUDIO_DEVICE (snd_out.c); at most max. 0
// while sound output is off. Any thread.
enum { AUDIO_DEVICE_NAME_MAX = 256 };
int audio_output_devices(char (*names)[AUDIO_DEVICE_NAME_MAX], int max);
