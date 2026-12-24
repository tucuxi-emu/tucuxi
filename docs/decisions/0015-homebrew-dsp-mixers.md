# 0015: Homebrew sound programs are carried out, not run

Status: accepted

## Context

A Wii program uploads its own code to the DSP. The SDK's is AX, which
Tucuxi carries out from its command lists. Homebrew brings something else,
and Tucuxi took it for AX and never answered, so no voice ever used up its
samples. That is worse than silence: Tetwiis waits for its music to stop
before it starts a game, and so hung.

The host survey saw five such programs in seven of its twenty titles.
Disassembled, they are two: libogc's **AESND** (one version) and **ASND**
(four versions, from 2010 to today).

## Decision

- **Emulate the two mixers at a high level**, in `dsp_mixer.c`: do what a
  mail asks for, on the voice block in guest memory, and answer as the
  program would.
- **Recognise them by their code, not by a list of hashes.** The program is
  searched for the instructions that compare the mails. The four ASND
  versions differ in two flag bits, the format mask and the order of stereo
  channels, and these are read from the program too. A build nobody has seen
  should work.
- **Copy the programs' quirks**, since they are what a Wii plays: no
  interpolation, a delay that ends inside a block silences the rest of it
  (ASND), and swapped channels in ASND's older versions.
- **Time comes from the audio DMA**, at the rate set in AICR. The idle skip
  stops at the DSP's next event, because AESND's blocks last only 2 ms, an
  eighth of a retrace.
- **Sound leaves through a sink** that is handed each DMA block. `run_guest`
  writes it to a WAV file (`WII_AUDIO_DUMP`); the Wii U plays it from a ring
  buffer (`wii/audio_ring.h`, `vm/audio.h`).
- **A slow guest's sound is stretched, at the same pitch**
  (`wii/audio_stretch.h`). When this was decided, OpenHCL ran at 55% of
  full speed on a Wii U and so made 55% of the sound needed. A longer buffer only moves those gaps;
  playing slower would lower the pitch by most of an octave.

## Alternatives

- **Interpreting DSP code** would cover every program, but costs a second
  interpreter and, by a rough estimate, tens of host instructions for each of
  about 40 DSP instructions per voice and sample. Worth reconsidering if a
  program turns up that brings its own mixer.

## Consequences

- A program with any other mixer is still taken for AX and stays silent.
- The DSP answers after a fixed 16 us, sooner than the real one, so a guest
  that measures its DSP load reads too little.
