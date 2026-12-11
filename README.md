# WiiToWiiU 

This is a project to allow running wii games in wii u mode on the wii u.

# Why? 

The Wii U has native backwards compatability to the Wii but destroys the video quality meaning often it is better to just play with high quality cables on the Wii than to play on the Wii U. It would be possible however to run higher quality videoin Wii U mode but due to the differences between gx2 and gx this requires a compatability layer to achieve. 

# How? 

As I am writing this version of the README no code has been written. I am formulating a plan first but here is how I intend to handle this:
- A virtual or emulated ios will be necessery as running in Wii U mode loses the vWii and the ios that comes with it. For memory allocation, controls, and general i/o to work and thus for any wii software to work the ios functions will need to be converted (likely in realtime; possibly on a different thread) to be compatable with the wii u system functions. This in of itself will be a large portion of work but the Wii powerpc machine code should be compatably with the wii u so this should still possible with full performance (maybe?). 
- The primary sauce of this project will be the gxTogx2 layer. To achieve this I plan on having a seperate thread for drawing if the wii us multitasking os doesn't fight too hard that should in theory allow the gx calls to be captured and for equivilant calls to be emited in gx2. In the best case this could possibly allow higher resolutions and other features but before that the primary goal will be native adjacent compatability and speed. 
- The overall idea is to either have a recompiler that converts a wii game into a wii u app statically or a realtime launcher that allows launching of wii games. The first target shall be a launcher but if performance is an issue static restructuring of ios and gx functions in the binary elf may still be an option

# Will this work?
Maybe? possibly, but no gurantee. I am gonna give it a shot using my CS knowlegde but at the moment its just an idea.

# Design

- `docs/cpu-side.md` — CPU-side plan: memory translation, virtual supervisor,
  IOS emulation and the execution-engine roadmap.
- `docs/phase1.md` — Phase 1 scope and implementation plan; code lives in `cpu/`.
- `docs/phase2.md` — virtual supervisor and Wii U VM host.
- `docs/phase3.md` — IOS IPC and the boot path.
- `docs/README.md` — documentation index.
- `docs/code-standards.md` — style, Doxygen, tests, commits and bookkeeping.
- `docs/progress.md` — implementation percentage by area, generated from
  `docs/progress.json` by `tools/progress.py`.
- `docs/ci.md` — Forgejo Actions build and check jobs.

# Building the test programs

Test programs live under `tools/wiiprogs` (Wii) and `tools/wiiuprogs` (Wii U). Each builds inside the official devkitPro container, pinned by digest, so no devkitPro packages are needed on the host.

Wii Remote smoke test:

```sh
cd tools/wiiprogs/wiimote
./build.sh
```

That produces `wiimote.dol`; see `tools/wiiprogs/wiimote/README.md` for details.

Wii U GX2 smoke test:

```sh
cd tools/wiiuprogs/gx2_triangle
./build.sh
```

That produces `build/gx2_triangle.rpx` and `build/gx2_triangle.wuhb`; see
`tools/wiiuprogs/gx2_triangle/README.md` for details.

# AI Disclosure 

This project intends to use AI models in order to help achieve this goal. Firstly, I am in the commits going to attempt to make it clear when AI was used and why it was used. This project would be possible without AI but most would not even attempt it due to how much time it would take. The return on doing a project such as this is limited dolphin already allows great emulated graphics and the Wii U is a weak device that has a graphics pipeline that is not portable thus this project without AI assistence would be an irrational use of time and resources for no good reason. Secondly, a compatability layer often has a large amount of boilerplate and redundant code that while boring and tedious to write is extremely necessery and thus a burden by using AI is lifted.  


