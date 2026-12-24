# Security

Tucuxi runs untrusted guest code inside a Wii U application. Most bugs that
let a guest program misbehave are ordinary bugs, but some matter more:

- a guest program reading or writing host memory outside its guest RAM;
- a guest path escaping the NAND root directory (`cpu/src/nand.c`);
- a crafted DOL, ELF, disc image or GX stream crashing or taking over the
  host process.

Please report these privately, not in a public issue, through GitHub's
[private vulnerability reporting](https://github.com/tucuxi-emu/tucuxi/security/advisories/new).
Include what you ran and how to reproduce it. You will get a reply, and the
fix will credit you unless you ask otherwise.

The released versions are previews. Fixes land on `main` and ship in the next
release; older releases are not patched.
