# AV Clock Level 3 High Level Test Specification Document

## Table of Contents

- [Acronyms, Terms and Abbreviations](#acronyms-terms-and-abbreviations)
- [Introduction](#introduction)
- [Module Description](#module-description)
- [Test Frame Specifications](#test-frame-specifications)
- [L3 Test Specification](#l3-test-specification)

## Acronyms, Terms and Abbreviations

- `HAL`    - Hardware Abstraction Layer
- `API`    - Application Programming Interface
- `L3`     - Level 3 Testing
- `NA`     - Not Applicable
- `Y`      - Yes
- `CB`     - Call-back function (suffix)
- `RDK`    - Reference Design Kit
- `EOS`    - End Of Stream
- `PCR`    - Program Clock Reference

## Introduction

This document provides an overview of the testing requirements for the AV Clock module. It outlines the scope of testing, objectives, testing levels and approaches, specific test requirements, and expected deliverables.

- AV Clock Interface Definitions - [AV Clock HAL](https://github.com/rdkcentral/rdk-halif-aidl/tree/0.7.1/avclock/current/com/rdk/hal/avclock)

- AV Clock Overview - [AV Clock Overview](https://wiki.rdkcentral.com/display/RDKHAL/AV+Clock)

## Module Description

The AV Clock HAL service links audio sinks and video sinks together to provide lip sync playback against a shared clock.

The audio and video sinks that are linked by an AV Clock form a sync group which share a common clock for presentation.

The AV Clock HAL allows the application to specify which video sink and audio sink(s) are linked in the sync group.

## Test Streams Specification

-Audio Test Config File - [Audio Test Config File](../../avclock_test_configuration/vts_l3_primeaudio_test_config.yaml)

-Video Test Config File - [Video Test Config File](../../avclock_test_configuration/vts_l3_primevideo_test_config.yaml)

-PCR Test Config File - [PCR Test Config File](../../avclock_test_configuration/vts_l3_AVClock_PCR.yaml)

## L3 Test Specification

### Prerequisites

#### AV Buffer

Audio frames , Video frames are supplied to the Audio Decoder , Video Decoder  during testing on AV Clock, which necessitates a pre-validated AVBuffer module. Therefore, the AVBuffer must successfully pass VTS L1, L2, and L3 testing before being used in the Audio Decoder tests.

### Audio Decoder 

Audio frames are supplied to the Audio Decoder during testing on AV Clock, which necessitates a pre-validated Audio Decoder module. Therefore, the AudioDecoder must successfully pass VTS L1, L2, and L3 testing before being used in the AV Clock tests.

### Video Decoder

Video frames are supplied to the Video Decoder during testing on AV Clock, which necessitates a pre-validated Video Decoder module. Therefore, the VideoDecoder must successfully pass VTS L1, L2, and L3 testing before being used in the AV Clock tests.

### Audio Sink

Decoded Audio frames are supplied to the Audio Sink during testing, which necessitates a pre-validated Audio Sink module. Therefore, the AudioSink must successfully pass VTS L1, L2, and L3 testing before being used in the AV Clock tests.

### Video Sink

Decoded Video frames are supplied to the Video Sink during testing, which necessitates a pre-validated Video Sink module. Therefore, the VideoSink must successfully pass VTS L1, L2, and L3 testing before being used in the AV Clock tests.

### Feature List

VTS L3 validates all the AV Clock features in both sequential and concurrent  modes (if the platform supports multiple AV Clock instances) as represented below.

### Sequential Clock Priming

The Sequential AV Clock test evaluates each AV Clock individually, one after another, to ensure functional correctness across all supported features. This approach helps isolate issues and verify that every AV Clock instance performs as expected in a standalone environment.

#### Audio Stream

```mermaid
block-beta
    block:1
        AudioStream("Audio Stream") space AVBuffer("AVBuffer") space AudioDecoder("AudioDecoder") space AudioSink("AudioSink") space AVClock("AV Clock") space Output("Output")
        AudioStream --> AVBuffer
        AVBuffer --> AudioDecoder
        AudioDecoder --> AudioSink
        AudioSink --> AVClock
        AVClock --> Output
    end
```
#### Video Stream

```mermaid
block-beta
    block:1
        VideoStream("Video Stream") space AVBuffer("AVBuffer") space VideoDecoder("VideoDecoder") space VideoSink("VideoSink") space AVClock("AV Clock") space Output("Output")
        VideoStream --> AVBuffer
        AVBuffer --> VideoDecoder
        VideoDecoder --> VideoSink
        VideoSink --> AVClock
        AVClock --> Output
    end
```

### Concurrent Clock Priming

The Concurrent Clocking test assesses the system's ability to handle multiple AV Clock operating simultaneously, each configured with different supported features. This test is designed to validate the robustness, resource management, and feature compatibility of the platform under concurrent load, and is applicable only if the platform supports multiple AV Clock instances.

#### Audio Stream
```mermaid
block-beta
columns 1
    block:1
        AudioStream_1("Audio Stream") space AVBuffer_1("AVBuffer") space AudioDecoder_1("AudioDecoder_1") space AudioSink_1("AudioSink") space AVClock_1("AVClock_1") space Output_1("Output")
        AudioStream_1 --> AVBuffer_1
        AVBuffer_1 --> AudioDecoder_1
        AudioDecoder_1 --> AudioSink_1
        AudioSink_1 --> AVClock_1
        AVClock_1 --> Output_1
    end
    space
    block:2
        AudioStream_2("Audio Stream") space AVBuffer_2("AVBuffer") space AudioDecoder_2("AudioDecoder_2") space AudioSink_2("AudioSink_2") space AVClock_2("AVClock_2") space Output_1("Output")
        AudioStream_2 --> AVBuffer_2
        AVBuffer_2 --> AudioDecoder_2
        AudioDecoder_2 --> AudioSink_2
        AudioSink_2 --> AVClock_2
        AVClock_2 --> Output_2
    end
    space
    block:N
        AudioStream_N("Audio Stream") space AVBuffer_N("AVBuffer") space AudioDecoder_N("AudioDecoder_N") space AudioSink_N("AudioSink_N") space AVClock_N("AVClock_N") space Output_N("Output")
        AudioStream_N --> AVBuffer_N
        AVBuffer_N --> AudioDecoder_N
        AudioDecoder_N--> AudioSink_N
        AudioSink_N --> AVClock_N
        AVClock_N --> Output_N
    end
```

#### Video Stream
```mermaid
block-beta
columns 1
    block:1
        VideoStream_1("Video Stream") space AVBuffer_1("AVBuffer") space VideoDecoder_1("VideoDecoder_1") space VideoSink_1("VideoSink") space AVClock_1("AVClock_1") space Output_1("Output")
        VideoStream_1 --> AVBuffer_1
        AVBuffer_1 --> VideoDecoder_1
        VideoDecoder_1 --> VideoSink_1
        VideoSink_1 --> AVClock_1
        AVClock_1 --> Output_1
    end
    space
    block:2
        VideoStream_2("Video Stream") space AVBuffer_2("AVBuffer") space VideoDecoder_2("VideoDecoder_2") space VideoSink_2("VideoSink_2") space AVClock_2("AVClock_2") space Output_1("Output")
        VideoStream_2 --> AVBuffer_2
        AVBuffer_2 --> VideoDecoder_2
        VideoDecoder_2 --> VideoSink_2
        VideoSink_2 --> AVClock_2
        AVClock_2 --> Output_2
    end
    space
    block:N
        VideoStream_N("Video Stream") space AVBuffer_N("AVBuffer") space VideoDecoder_N("VideoDecoder_N") space VideoSink_N("VideoSink_N") space AVClock_N("AVClock_N") space Output_N("Output")
        VideoStream_N --> AVBuffer_N
        AVBuffer_N --> VideoDecoder_N
        VideoDecoder_N--> VideoSink_N
        VideoSink_N --> AVClock_N
        AVClock_N --> Output_N
    end
```

### Test Cases

Each scenario runs as two tests: `AVClock_Sequential_<Scenario>` (one AV Clock instance at a time) and `AVClock_Concurrent_<Scenario>` (all AV Clock instances at the same time, each with its own decoders and sinks; skipped when fewer than two can run). Each test runs non-secure and then secure (secure is skipped when no decoder supports it, and for PCR). Decoders and sinks are only used when the platform profile lists them.

|#|Scenario|Clock Mode|Sources|Playback Rate|
|-|--------|----------|-------|-------------|
|1|AutoAudioOnly|AUTO|Audio|1.0|
|2|AutoVideoOnly|AUTO|Video|1.0|
|3|AutoAudioVideo|AUTO|Audio + Video|1.0|
|4|AutoAudioBeforeVideo|AUTO|Audio, then video 1 s after the clock primed|1.0|
|5|AutoVideoBeforeAudio|AUTO|Video, then audio 1 s after the clock primed|1.0|
|6|AudioMasterAudioOnly|AUDIO_MASTER|Audio|1.0|
|7|AudioMasterAudioVideo|AUDIO_MASTER|Audio + Video|1.0|
|8|VideoMasterVideoOnly|VIDEO_MASTER|Video|1.0|
|9|VideoMasterAudioVideo|VIDEO_MASTER|Audio + Video|1.0|
|10|PCRMode|PCR|PCR samples|- (must be rejected)|
|11|AutoSetAudioPlayRatePause|AUTO|Audio|1.0, 0.0 for 400 ms 3 s after priming, then 1.0|
|12|AutoSetAudioPlayRateFastForward|AUTO|Audio|2.0|
|13|AutoSetVideoPlayRatePause|AUTO|Video|1.0, 0.0 for 400 ms 3 s after priming, then 1.0|
|14|AutoSetVideoPlayRateFastForward|AUTO|Video|2.0|

"AudioMaster with video only" and "VideoMaster with audio only" are not run: without the master source the clock never primes, so the sinks cannot play.

Checks in every session:

- The clock mode and playback rate read back as set; in PCR mode the playback rate is rejected
- The clock is unprimed (`getCurrentClockTime()` returns null) after `start()` until a source primes it
- `onPrimed()` fires exactly once with a valid `ClockTime`, and later readings never go back from it
- Once primed, the clock never returns to null and never goes backwards
- The clock runs at the expected rate (measured with `ClockTime.sampleTimestampNs`), never stalls while playing, and does not move while paused
- The clock reaches the end of stream PTS reported by each sink (audio / video), or keeps moving until the last PCR sample (PCR)
