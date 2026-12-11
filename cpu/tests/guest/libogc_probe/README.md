# libogc probe

Minimal unmodified-libogc application: opens `/dev/es`, calls `ES_GetTitleID`,
stores fd/result/title id at `0x80001000`, and loops.

It is a bring-up probe, not a test-kit app. The current VM gets through
`SYS_Init` DSP bootstrap but ends in `KThreadIdleMain` with the IPC IRQ
pending; the CPU instruction set is no longer the first blocker.

```sh
./build.sh
../../../build/run_guest libogc_probe.dol 300000 0x80001000
```
