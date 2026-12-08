// Runs the unmodified AOSP DPFrequency (test/../native/reference) on a scenario.
// usage: dp_run scenario.txt in.f32 out.f32   (interleaved stereo float, 48 kHz)
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "dsp/DPFrequency.h"
using namespace dp_fx;
int main(int argc, char **argv) {
    FILE *sc = fopen(argv[1], "r");
    float inG, outG; int nmbc;
    float eq[15], post[9], lim[4];
    char tag[16];
    if (fscanf(sc, "%15s %f %f", tag, &inG, &outG) != 3) return 2;
    fscanf(sc, "%15s", tag); for (int i = 0; i < 15; i++) fscanf(sc, "%f", &eq[i]);
    fscanf(sc, "%15s %d", tag, &nmbc);
    std::vector<std::vector<float>> mbc(nmbc, std::vector<float>(10));
    for (auto &b : mbc) for (auto &v : b) fscanf(sc, "%f", &v);
    fscanf(sc, "%15s", tag); for (int i = 0; i < 9; i++) fscanf(sc, "%f", &post[i]);
    fscanf(sc, "%15s", tag); for (int i = 0; i < 4; i++) fscanf(sc, "%f", &lim[i]);
    const float cut[15] = {31.6f,50.2f,79.4f,126.5f,200.0f,316.2f,502.0f,794.0f,1265.0f,2000.0f,3162.0f,5020.0f,7937.0f,12649.0f,20000.0f};
    DPFrequency dp;
    dp.init(2, true, 15, nmbc > 0, nmbc > 0 ? nmbc : 1, true, 4, true);
    for (int ch = 0; ch < 2; ch++) {
        DPChannel *c = dp.getChannel(ch);
        c->setInputGain(inG);
        DPEq *pe = c->getPreEq(); pe->setEnabled(true);
        for (int b = 0; b < 15; b++) { DPEqBand eb; eb.init(true, cut[b], eq[b]); pe->setBand(b, eb); }
        DPMbc *m = c->getMbc(); m->setEnabled(nmbc > 0);
        for (int b = 0; b < nmbc; b++) {
            auto &v = mbc[b]; DPMbcBand mb;
            mb.init(true, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9]);
            m->setBand(b, mb);
        }
        DPEq *po = c->getPostEq(); po->setEnabled(post[0] > 0.5f);
        for (int b = 0; b < 4; b++) { DPEqBand eb; eb.init(true, post[1 + 2 * b], post[2 + 2 * b]); po->setBand(b, eb); }
        DPLimiter *l = c->getLimiter(); l->setEnabled(true);
        l->setLinkGroup(0); l->setThreshold(lim[0]); l->setAttackTime(lim[1]);
        l->setReleaseTime(lim[2]); l->setRatio(lim[3]); l->setPostGain(outG);
    }
    dp.configure(2048, 1024, 48000);
    FILE *fi = fopen(argv[2], "rb");
    fseek(fi, 0, SEEK_END); long n = ftell(fi) / 4; fseek(fi, 0, SEEK_SET);
    std::vector<float> in(n), out(n);
    fread(in.data(), 4, n, fi);
    long chunk = getenv("CHUNK") ? atol(getenv("CHUNK")) * 2 : 960;
    // in app-sized buffers (480 frames) like AudioFlinger
    for (long off = 0; off < n; off += chunk) {
        long len = (n - off < chunk) ? n - off : chunk;
        dp.processSamples(in.data() + off, out.data() + off, len);
    }
    FILE *fo = fopen(argv[3], "wb"); fwrite(out.data(), 4, n, fo); fclose(fo);
    return 0;
}
