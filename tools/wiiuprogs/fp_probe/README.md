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

## Paired singles

After the scalar lines the program saves `paired singles next; ...` and only
then executes its first paired-single instruction: a report that ends there
means apps cannot use them, and `WII_RECOMP_NATIVE_PS` must stay off.

It then checks, in this order:

- that the `lfd`/`ps_merge` sequences the recompiler uses to move a register
  pair give back both slots bit for bit, also right after an unrelated `lfd`;
- every native `ps_` operation over 14 single-precision values, with
  different values in the two slots; `result` counts a difference in either;
- the float forms of `psq_l` and `psq_st` (GQR0 = 0). `helper` must be 0:
  otherwise the inline path was not the one measured.

`info:` lines show what the hardware does with values that are not singles,
where the interpreter rounds. They are not failures.

Press HOME to leave.
