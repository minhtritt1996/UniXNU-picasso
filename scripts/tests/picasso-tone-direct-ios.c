// Hardware validation helper: drive the PicassoAudio user client directly with
// a deterministic 880 Hz stereo tone. This avoids depending on launchd/XPC
// bootstrap context while still exercising the real DSP DMA/amplifier path.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <mach/mach.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "../../package/PicassoAudioAbi.h"

#define SAMPLE_RATE 48000u
#define CHANNELS 2u
#define FRAMES_PER_CHUNK 1024u
#define TONE_SECONDS 5u
#define TONE_FREQUENCY 880.0
#define TONE_AMPLITUDE 11000.0
#define PI 3.14159265358979323846

static kern_return_t call(io_connect_t connect, unsigned selector, const void *input, size_t inputBytes, void *output, size_t *outputBytes) {
    return IOConnectCallStructMethod(connect, selector, input, inputBytes, output, outputBytes);
}

static int waitService(io_connect_t *connectOut) {
    for (unsigned attempt = 0; attempt < 180; attempt++) {
        io_service_t service = IOServiceGetMatchingService(MACH_PORT_NULL, IOServiceMatching(PICASSO_AUDIO_CLASS));
        if (service) {
            io_connect_t connect = 0;
            kern_return_t rc = IOServiceOpen(service, mach_task_self(), 0, &connect);
            IOObjectRelease(service);
            if (!rc) {
                *connectOut = connect;
                return 0;
            }
            fprintf(stderr, "picasso-tone-direct: IOServiceOpen rc=%x\n", rc);
        }
        usleep(500000);
    }
    fprintf(stderr, "picasso-tone-direct: PicassoAudio service not available\n");
    return 2;
}

static int waitState(io_connect_t connect, uint32_t wanted, unsigned retries) {
    for (unsigned attempt = 0; attempt < retries; attempt++) {
        PicassoAudioStatus status;
        size_t size = sizeof status;
        kern_return_t rc = call(connect, PicassoAudioGetStatus, NULL, 0, &status, &size);
        if (!rc && size == sizeof status && status.version == 1) {
            if (status.state == wanted) return 0;
            if (status.state == PicassoAudioFailed || status.error) {
                fprintf(stderr, "picasso-tone-direct: state=%u error=%d\n", status.state, status.error);
                return 3;
            }
        }
        usleep(10000);
    }
    fprintf(stderr, "picasso-tone-direct: timeout waiting for state %u\n", wanted);
    return 4;
}


static int micTest(io_connect_t connect) {
    PicassoAudioFormat format = {PicassoAudioVersion, PicassoAudioRate, 1, PicassoAudioBits};
    kern_return_t rc = call(connect, PicassoAudioInputBegin, &format, sizeof format, NULL, NULL);
    if (rc) {
        fprintf(stderr, "picasso-tone-direct: input begin rc=%x\n", rc);
        return 8;
    }
    unsigned peak = 0, packets = 0;
    uint64_t delivered = 0;
    for (unsigned elapsed = 0; elapsed < 800; elapsed++) {
        PicassoAudioInputData packet;
        size_t size = sizeof packet;
        rc = call(connect, PicassoAudioInputRead, NULL, 0, &packet, &size);
        if (!rc && size == sizeof packet && packet.version == 1 && packet.bytes <= sizeof packet.data) {
            packets++;
            delivered += packet.bytes / 2;
            for (unsigned i = 0; i + 1 < packet.bytes; i += 2) {
                int sample = (int16_t)((uint16_t)packet.data[i] | ((uint16_t)packet.data[i + 1] << 8));
                unsigned magnitude = sample < 0 ? (unsigned)-sample : (unsigned)sample;
                if (magnitude > peak) peak = magnitude;
            }
        } else if (rc != kIOReturnNoSpace) {
            fprintf(stderr, "picasso-tone-direct: input read rc=%x\n", rc);
            (void)call(connect, PicassoAudioInputStop, NULL, 0, NULL, NULL);
            return 9;
        }
        PicassoAudioInputState status;
        size_t statusSize = sizeof status;
        kern_return_t src = call(connect, PicassoAudioInputStatus, NULL, 0, &status, &statusSize);
        if (!src && statusSize == sizeof status && status.version == 1) {
            if (status.state == PicassoAudioFailed || status.error) {
                fprintf(stderr, "picasso-tone-direct: input state=%u error=%d\n", status.state, status.error);
                (void)call(connect, PicassoAudioInputStop, NULL, 0, NULL, NULL);
                return 10;
            }
            if (status.capturedFrames >= SAMPLE_RATE * 2 && delivered >= SAMPLE_RATE) break;
        }
        usleep(5000);
    }
    (void)call(connect, PicassoAudioInputStop, NULL, 0, NULL, NULL);
    usleep(300000);
    PicassoAudioInputState status;
    size_t statusSize = sizeof status;
    rc = call(connect, PicassoAudioInputStatus, NULL, 0, &status, &statusSize);
    if (rc || statusSize != sizeof status || status.version != 1) {
        fprintf(stderr, "picasso-tone-direct: input final status rc=%x\n", rc);
        return 11;
    }
    printf("picasso-tone-direct: input state=%u captured=%llu delivered=%llu gaps=%llu overruns=%llu peak=%u packets=%u error=%d\n",
        status.state, status.capturedFrames, status.deliveredFrames, status.gapFrames,
        status.overruns, status.peak, packets, status.error);
    if (status.capturedFrames < SAMPLE_RATE || delivered < SAMPLE_RATE / 2 || !peak) return 12;
    return 0;
}

int main(void) {
    io_connect_t connect = 0;
    int failure = waitService(&connect);
    if (failure) return failure;

    PicassoAudioFormat format = {PicassoAudioVersion, PicassoAudioRate, PicassoAudioChannels, PicassoAudioBits};
    kern_return_t rc = call(connect, PicassoAudioBegin, &format, sizeof format, NULL, NULL);
    if (rc) {
        fprintf(stderr, "picasso-tone-direct: begin rc=%x\n", rc);
        IOServiceClose(connect);
        return 5;
    }
    failure = waitState(connect, PicassoAudioRunning, 300);
    if (failure) {
        (void)call(connect, PicassoAudioCancel, NULL, 0, NULL, NULL);
        IOServiceClose(connect);
        return failure;
    }

    const uint32_t totalFrames = SAMPLE_RATE * TONE_SECONDS;
    uint32_t framePosition = 0;
    while (framePosition < totalFrames) {
        int16_t pcm[FRAMES_PER_CHUNK * CHANNELS];
        uint32_t frames = totalFrames - framePosition;
        if (frames > FRAMES_PER_CHUNK) frames = FRAMES_PER_CHUNK;
        for (uint32_t i = 0; i < frames; i++) {
            uint32_t position = framePosition + i;
            double t = (double)position / (double)SAMPLE_RATE;
            double edge = 1.0;
            if (position < SAMPLE_RATE / 100) edge = (double)position / (SAMPLE_RATE / 100);
            if (totalFrames - position < SAMPLE_RATE / 100) edge = (double)(totalFrames - position) / (SAMPLE_RATE / 100);
            int16_t value = (int16_t)(sin(2.0 * PI * TONE_FREQUENCY * t) * TONE_AMPLITUDE * edge);
            pcm[i * CHANNELS] = value;
            pcm[i * CHANNELS + 1] = value;
        }
        rc = call(connect, PicassoAudioWrite, pcm, frames * CHANNELS * sizeof(int16_t), NULL, NULL);
        if (rc == kIOReturnNoSpace) {
            usleep(5000);
            continue;
        }
        if (rc) {
            fprintf(stderr, "picasso-tone-direct: write rc=%x at frame=%u\n", rc, framePosition);
            (void)call(connect, PicassoAudioCancel, NULL, 0, NULL, NULL);
            IOServiceClose(connect);
            return 6;
        }
        framePosition += frames;
        usleep(10000);
    }

    rc = call(connect, PicassoAudioEnd, NULL, 0, NULL, NULL);
    if (rc) {
        fprintf(stderr, "picasso-tone-direct: end rc=%x\n", rc);
        IOServiceClose(connect);
        return 7;
    }
    failure = waitState(connect, PicassoAudioIdle, 1000);
    PicassoAudioStatus status;
    size_t size = sizeof status;
    rc = call(connect, PicassoAudioGetStatus, NULL, 0, &status, &size);
    if (!rc && size == sizeof status) {
        printf("picasso-tone-direct: state=%u submitted=%llu dma=%llu returned=%llu replies=%u drained=%u error=%d\n",
            status.state, status.submittedBytes, status.dmaBytes, status.returnedBytes,
            status.writeReplies, status.drained, status.error);
    }
    if (!failure) failure = micTest(connect);
    IOServiceClose(connect);
    return failure;
}
