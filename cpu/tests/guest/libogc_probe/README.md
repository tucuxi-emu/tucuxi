# libogc probe

Minimal unmodified-libogc application: opens `/dev/es`, calls `ES_GetTitleID`,
stores fd/result/title id at `0x80001000`, and loops.

It is a bring-up probe, not a test-kit app. The current VM reaches
`SYS_Init` and then blocks polling SI registers at `0xCC0050xx`; the CPU
instruction set is no longer the first blocker.

```sh
./build.sh
../../../build/run_guest libogc_probe.dol 300000 0x80001000
```
