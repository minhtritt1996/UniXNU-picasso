// Hardware validation helper: emit a deterministic 880 Hz stereo tone through
// the system audio output using only public AudioQueue APIs.
#include <AudioToolbox/AudioQueue.h>
#include <CoreFoundation/CoreFoundation.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SAMPLE_RATE 48000u
#define CHANNELS 2u
#define FRAMES_PER_BUFFER 4096u
#define BUFFER_COUNT 3u
#define TONE_SECONDS 5u
#define TONE_FREQUENCY 880.0
#define TONE_AMPLITUDE 11000.0
#define PI 3.14159265358979323846

static volatile uint32_t framePosition;
static volatile int finished;

static void fillBuffer(AudioQueueBufferRef buffer) {
    int16_t *samples = (int16_t *)buffer->mAudioData;
    uint32_t frames = buffer->mAudioDataBytesCapacity / (sizeof(int16_t) * CHANNELS);
    uint32_t total = SAMPLE_RATE * TONE_SECONDS;
    uint32_t start = framePosition;
    for (uint32_t i = 0; i < frames; i++) {
        uint32_t position = start + i;
        double sample = 0.0;
        if (position < total) {
            double t = (double)position / (double)SAMPLE_RATE;
            double edge = 1.0;
            if (position < SAMPLE_RATE / 100) edge = (double)position / (SAMPLE_RATE / 100);
            if (total - position < SAMPLE_RATE / 100) edge = (double)(total - position) / (SAMPLE_RATE / 100);
            sample = sin(2.0 * PI * TONE_FREQUENCY * t) * TONE_AMPLITUDE * edge;
        }
        int16_t value = (int16_t)sample;
        samples[i * CHANNELS] = value;
        samples[i * CHANNELS + 1] = value;
    }
    buffer->mAudioDataByteSize = frames * sizeof(int16_t) * CHANNELS;
    framePosition = start + frames;
}

static void toneCallback(void *userData, AudioQueueRef queue, AudioQueueBufferRef buffer) {
    (void)userData;
    if (framePosition < SAMPLE_RATE * TONE_SECONDS) {
        fillBuffer(buffer);
        OSStatus status = AudioQueueEnqueueBuffer(queue, buffer, 0, NULL);
        if (status != noErr) {
            fprintf(stderr, "AudioQueueEnqueueBuffer failed: %d\n", (int)status);
            finished = 1;
        }
    } else {
        finished = 1;
    }
}

int main(void) {
    AudioStreamBasicDescription format;
    memset(&format, 0, sizeof(format));
    format.mSampleRate = SAMPLE_RATE;
    format.mFormatID = kAudioFormatLinearPCM;
    format.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    format.mBytesPerPacket = sizeof(int16_t) * CHANNELS;
    format.mFramesPerPacket = 1;
    format.mBytesPerFrame = sizeof(int16_t) * CHANNELS;
    format.mChannelsPerFrame = CHANNELS;
    format.mBitsPerChannel = 16;

    AudioQueueRef queue = NULL;
    OSStatus status = AudioQueueNewOutput(&format, toneCallback, NULL, NULL, NULL, 0, &queue);
    if (status != noErr) {
        fprintf(stderr, "AudioQueueNewOutput failed: %d\n", (int)status);
        return 2;
    }

    AudioQueueBufferRef buffers[BUFFER_COUNT];
    for (uint32_t i = 0; i < BUFFER_COUNT; i++) {
        status = AudioQueueAllocateBuffer(queue, FRAMES_PER_BUFFER * sizeof(int16_t) * CHANNELS, &buffers[i]);
        if (status != noErr) {
            fprintf(stderr, "AudioQueueAllocateBuffer failed: %d\n", (int)status);
            AudioQueueDispose(queue, true);
            return 3;
        }
        fillBuffer(buffers[i]);
        status = AudioQueueEnqueueBuffer(queue, buffers[i], 0, NULL);
        if (status != noErr) {
            fprintf(stderr, "initial AudioQueueEnqueueBuffer failed: %d\n", (int)status);
            AudioQueueDispose(queue, true);
            return 4;
        }
    }

    status = AudioQueueStart(queue, NULL);
    if (status != noErr) {
        fprintf(stderr, "AudioQueueStart failed: %d\n", (int)status);
        AudioQueueDispose(queue, true);
        return 5;
    }
    printf("picasso-tone: queued 880 Hz stereo PCM at 48000 Hz for %u seconds\n", TONE_SECONDS);
    fflush(stdout);

    for (uint32_t waited = 0; waited < (TONE_SECONDS + 2) * 10 && !finished; waited++) usleep(100000);
    AudioQueueStop(queue, true);
    AudioQueueDispose(queue, true);
    if (!finished) {
        fprintf(stderr, "picasso-tone: timed out waiting for output callbacks\n");
        return 6;
    }
    printf("picasso-tone: completed framePosition=%u\n", framePosition);
    return 0;
}
