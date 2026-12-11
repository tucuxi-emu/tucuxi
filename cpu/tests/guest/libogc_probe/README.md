# libogc probe

Minimal application using unmodified libogc 3.2.1: opens `/dev/es`, calls
`ES_GetTitleID`, stores fd/result/title id at `0x80001000`, then executes `sc`
to report successful completion to the host/Wii U test runner.

The current host VM reaches `main` and produces result 0 with title id
`00000001:00000002`. The descriptor is currently 2 because startup has already
opened and closed another device; the descriptor value is not the invariant.

```sh
./build.sh
../../../build/run_guest libogc_probe.dol 300000 0x80001000
```

Expected run summary includes `halt: sc`, `mem[0x80001004] = 0x00000000`,
`mem[0x80001008] = 0x00000001` and `mem[0x8000100C] = 0x00000002`.
