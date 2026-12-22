# fp_probe

Compares the console's FPU with the interpreter, for the floating-point
operations the recompiler emits natively (ADR 0009, "Floating point").

Each operation is compiled as a guest block and runs from the codegen area
over 18 operands in every position (zeros, denormals, ordinary numbers,
overflow, infinities, quiet and signalling NaNs), the four rounding modes and
both NI settings. `wii_cpu_execute` runs the same instruction from the same
state. The program writes `sd:/fp_probe.txt` and shows the same lines:

    fadd    ni=0 cases=1296 result=0 fpscr=0(00000000) cr=0

`result`, `fpscr` and `cr` count differences; the FPSCR figure in brackets has
every bit that ever differed. An `e.g.` line gives the first difference.

A difference is not a fault in the native code: the Wii's FPU is the Wii U's,
so the console's answer is the reference and the line lists what the
interpreter gets wrong. `host fpscr` at the end must say `kept`: generated code
has to give C code its own rounding mode back.

Press HOME to leave.
