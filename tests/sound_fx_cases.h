// The effects the golden numbers are for: every table of both reverbs, every channel layout, and the others' main paths.
enum { CASES = 16 };
static int fx_case(int k, SndEffect *e) {
    static const uint8_t layout[4] = {6, 2, 4, 1};
    memset(e, 0, sizeof *e);
    e->is_new = e->enabled = 1;
    SndFxPorts *ports = (SndFxPorts *)e->param;
    const int channels = layout[k % 4];
    for (int c = 0; c < 6; c++) ports->in[c] = (uint8_t)c, ports->out[c] = (uint8_t)(6 + c);
    ports->channels = ports->channels_max = (uint16_t)channels;
    if (k < 5) {
        SndFxReverb *p = (SndFxReverb *)e->param;
        *p = (SndFxReverb){*ports, 48 << 14, k, 14000, 16384 * (k == 4 ? 9 : 5), k % 4, 12000, 16384 * (k + 1), 9000 + 1800 * k, 3000 * k, 11000, 15000, 4000, 0};
        e->type = SND_FX_REVERB;
    } else if (k < 10) {
        SndFxReverb3d *p = (SndFxReverb3d *)e->param;
        const float n = (float)(k - 5);
        *p = (SndFxReverb3d){*ports, 0, 48000, -800 * n, 5000, 1 + n, 0.4f + 0.3f * n, -500, -900 + 300 * n, -200 * n, 25 * n, 0.007f * n, 0.011f + 0.02f * n, 100 - 25 * n, 0.3f, 0};
        e->type = SND_FX_REVERB3D;
    } else if (k < 14) {
        SndFxDelay *p = (SndFxDelay *)e->param;
        *p = (SndFxDelay){*ports, 400, (uint32_t)(40 + 90 * (k - 10)), 48000u << 14, 15000, 12000, 13000, 5000, (uint32_t)(4000 * (k - 9)), (uint32_t)(3000 * (k - 9)), 0};
        e->type = SND_FX_DELAY;
    } else {
        SndFxCompressor *p = (SndFxCompressor *)e->param;
        *p = (SndFxCompressor){*ports, 48000, -20 + 8 * (float)(k - 14), 4, 0, 0, 0.01f, 0.02f, 0.001f, 3, 0, (uint8_t)(k - 14), 1, 0};
        e->type = SND_FX_COMPRESSOR;
    }
    return channels;
}
static void fx_after(SndEffect *e) {   // what the game sends from the second update on
    e->is_new = 0;
    e->param[e->type == SND_FX_REVERB ? offsetof(SndFxReverb, status) : e->type == SND_FX_REVERB3D ? offsetof(SndFxReverb3d, status) : offsetof(SndFxDelay, status)] = 2;
}
static void fx_input(int k, int frame, float *samples) {   // 12 buffers of 240: a burst, then silence for the reverbs and delays
    for (int c = 0; c < 6; c++)
        for (int i = 0; i < 240; i++) {
            const int t = frame * 240 + i, on = k >= 14 ? t % 9600 < 4800 : t < 2400;
            samples[c * 240 + i] = on ? sinf((float)t * 0.03f * (float)(c + 1)) * (k >= 14 ? 0.9f : 0.5f) : 0;
        }
}
