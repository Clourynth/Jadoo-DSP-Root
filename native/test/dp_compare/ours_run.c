/* Same scenario through the library's public entry point. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "essential.h"
extern audio_effect_library_t AELI;
static const effect_uuid_t U = { 0x54f28b42, 0xa800, 0x4422, 0xacde, { 0x1a, 0x71, 0x8d, 0x01, 0x65, 0x91 } };
static effect_handle_t h;
static void setp(int32_t id, const float *v, int n) {
    uint8_t buf[sizeof(effect_param_t) + 4 + 4 * 64] = {0};
    effect_param_t *p = (effect_param_t *)buf; int32_t r = 0; uint32_t rs = 4;
    p->psize = 4; p->vsize = 4 * n; memcpy(p->data, &id, 4); memcpy(p->data + 4, v, 4 * n);
    (*h)->command(h, EFFECT_CMD_SET_PARAM, sizeof(effect_param_t) + 4 + 4 * n, p, &rs, &r);
}
int main(int argc, char **argv) {
    FILE *sc = fopen(argv[1], "r"); float inG, outG; int nmbc; float eq[15], post[9], lim[4]; char tag[16];
    if (fscanf(sc, "%15s %f %f", tag, &inG, &outG) != 3) return 2;
    fscanf(sc, "%15s", tag); for (int i = 0; i < 15; i++) fscanf(sc, "%f", &eq[i]);
    fscanf(sc, "%15s %d", tag, &nmbc);
    float mbc[32][11];
    for (int b = 0; b < nmbc; b++) { mbc[b][0] = (float)b; for (int i = 1; i <= 10; i++) fscanf(sc, "%f", &mbc[b][i]); }
    fscanf(sc, "%15s", tag); for (int i = 0; i < 9; i++) fscanf(sc, "%f", &post[i]);
    fscanf(sc, "%15s", tag); for (int i = 0; i < 4; i++) fscanf(sc, "%f", &lim[i]);
    AELI.create_effect(&U, 0, 0, &h);
    effect_config_t c; memset(&c, 0, sizeof c);
    c.inputCfg.samplingRate = c.outputCfg.samplingRate = 48000;
    c.inputCfg.channels = c.outputCfg.channels = 3; /* stereo out mask */
    c.inputCfg.format = c.outputCfg.format = 5; /* float */
    c.outputCfg.accessMode = 0; c.inputCfg.mask = c.outputCfg.mask = EFFECT_CONFIG_ALL;
    int32_t r; uint32_t rs = 4;
    (*h)->command(h, EFFECT_CMD_SET_CONFIG, sizeof c, &c, &rs, &r);
    (*h)->command(h, EFFECT_CMD_ENABLE, 0, NULL, &rs, &r);
    float fms = 42.0f; setp(0x50, &fms, 1);
    setp(0x10, &inG, 1); setp(0x11, &outG, 1);
    float both[30]; memcpy(both, eq, 60); memcpy(both + 15, eq, 60); setp(0x30, both, 30);
    for (int b = 0; b < nmbc; b++) setp(0x41, mbc[b], 11);
    float cnt; int32_t ni = nmbc; memcpy(&cnt, &ni, 4); setp(0x40, &cnt, 1);
    setp(0x42, post, 9);
    setp(0x12, &lim[0], 1); setp(0x13, &lim[1], 3);
    FILE *fi = fopen(argv[2], "rb"); fseek(fi, 0, SEEK_END); long n = ftell(fi) / 4; fseek(fi, 0, SEEK_SET);
    long chunk = getenv("CHUNK") ? atol(getenv("CHUNK")) * 2 : 960;
    float *in = malloc(4 * n), *out = malloc(4 * n); fread(in, 4, n, fi);
    for (long off = 0; off < n; off += chunk) {
        long len = (n - off < chunk) ? n - off : chunk;
        audio_buffer_t bi, bo; bi.frameCount = bo.frameCount = len / 2; bi.raw = in + off; bo.raw = out + off;
        (*h)->process(h, &bi, &bo);
    }
    FILE *fo = fopen(argv[3], "wb"); fwrite(out, 4, n, fo); fclose(fo);
    return 0;
}
