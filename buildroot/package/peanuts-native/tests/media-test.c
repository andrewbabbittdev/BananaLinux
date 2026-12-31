// SPDX-License-Identifier: GPL-3.0-or-later
// Device check of 0011-linux-media-decoder.patch: media-test <video.h264> <audio.aac> [rounds]
// The video is Annex B with access unit delimiters, 1280x720; the audio is 48 kHz stereo AAC-LC in ADTS.
#include <assert.h>
#include <media/NdkMediaCodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint8_t *load(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    rewind(f);
    uint8_t *p = malloc(*size);
    assert(p && fread(p, 1, *size, f) == *size);
    fclose(f);
    return p;
}

// The next access unit (at an H.264 delimiter) or ADTS frame.
static size_t next_unit(const uint8_t *p, size_t size, int video) {
    if (!video) return ((p[3] & 3) << 11) | (p[4] << 3) | (p[5] >> 5);
    for (size_t i = 4; i + 4 < size; i++)
        if (!p[i] && !p[i + 1] && !p[i + 2] && p[i + 3] == 1 && (p[i + 4] & 31) == 9) return i;
    return size;
}

static int drain(AMediaCodec *c, int video, size_t *bytes, int *ended) {
    int count = 0;
    for (;;) {
        AMediaCodecBufferInfo info;
        ssize_t i = AMediaCodec_dequeueOutputBuffer(c, &info, 0);
        if (i == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat *f = AMediaCodec_getOutputFormat(c);
            int32_t v = 0;
            assert(AMediaFormat_getInt32(f, video ? AMEDIAFORMAT_KEY_WIDTH : AMEDIAFORMAT_KEY_CHANNEL_COUNT, &v));
            assert(v == (video ? 1280 : 2));
            AMediaFormat_delete(f);
            continue;
        }
        if (i < 0) return count;
        size_t n = 0;
        uint8_t *out = AMediaCodec_getOutputBuffer(c, i, &n);
        if (info.size) { assert(out && n == (size_t)info.size); *bytes += n; count++; }
        if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) *ended = 1;
        AMediaCodec_releaseOutputBuffer(c, i, false);
    }
}

static void decode(const char *mime, const uint8_t *data, size_t size, int video, int report) {
    AMediaCodec *c = AMediaCodec_createDecoderByType(mime);
    AMediaFormat *f = AMediaFormat_new();
    assert(c && f);
    if (video) {
        AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_WIDTH, 1280);
        AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_HEIGHT, 720);
    } else {
        static const uint8_t csd[] = {0x11, 0x90};
        AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, 48000);
        AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, 2);
        AMediaFormat_setBuffer(f, "csd-0", csd, sizeof csd);
    }
    assert(AMediaCodec_configure(c, f, NULL, NULL, 0) == AMEDIA_OK);
    assert(AMediaCodec_start(c) == AMEDIA_OK);
    AMediaFormat_delete(f);

    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    size_t at = 0, bytes = 0;
    int in = 0, out = 0, ended = 0;
    while (!ended) {
        ssize_t i = AMediaCodec_dequeueInputBuffer(c, 0);
        if (i >= 0) {
            size_t cap = 0, len = 0, skip = 0;
            uint8_t *buf = AMediaCodec_getInputBuffer(c, i, &cap);
            if (at < size) {
                len = next_unit(data + at, size - at, video);
                skip = video ? 0 : (data[at + 1] & 1) ? 7 : 9;   // raw AAC, as the game's container gives it
                assert(len > skip && len - skip <= cap);
                memcpy(buf, data + at + skip, len - skip);
            }
            assert(AMediaCodec_queueInputBuffer(c, i, 0, len - skip, (uint64_t)in * 1000,
                                                len ? 0 : AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) == AMEDIA_OK);
            at += len;
            if (len) in++;
        }
        out += drain(c, video, &bytes, &ended);
    }
    clock_gettime(CLOCK_MONOTONIC, &b);
    double s = b.tv_sec - a.tv_sec + (b.tv_nsec - a.tv_nsec) / 1e9;
    assert(out >= in - 1 && bytes);
    if (report) printf("%s: %d in, %d out, %.0f per second\n", mime, in, out, out / s);
    assert(AMediaCodec_flush(c) == AMEDIA_OK);
    AMediaCodec_stop(c);
    AMediaCodec_delete(c);
}

static long rss_kb(void) {
    long pages = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    assert(f && fscanf(f, "%*s %ld", &pages) == 1);
    fclose(f);
    return pages * 4;
}

int main(int argc, char **argv) {
    assert(argc >= 3);
    size_t vs, as;
    uint8_t *video = load(argv[1], &vs), *audio = load(argv[2], &as);
    int rounds = argc > 3 ? atoi(argv[3]) : 10;
    assert(!AMediaCodec_createDecoderByType("video/x-vnd.on2.vp9"));
    long early = 0;
    for (int r = 0; r < rounds; r++) {
        decode("video/avc", video, vs, 1, !r);
        decode("audio/mp4a-latm", audio, as, 0, !r);
        if (r == 2) early = rss_kb();
    }
    printf("memory after round 3: %ld kB, after round %d: %ld kB\n", early, rounds, rss_kb());
    free(video);
    free(audio);
    puts("media-test: passed");
    return 0;
}
