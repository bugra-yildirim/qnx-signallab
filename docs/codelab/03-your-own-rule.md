# 3. Your own rule

`REAL RECORDED DATA` `ACCELERATED REPLAY` `LIVE QNX EXECUTION` · *about 15 minutes*

> The pump's operators know their machine. *"When the valve sticks, the flow drops below 31
> litres per minute,"* one of them says. *"We would like that rule on its own LED, next to the
> AI's advisory."*

**You will learn** how to write a rule of your own with the **Formula** block, connect it to an
output, run it on QNX and tune it while it runs.

## 3.1 Write the rule

1. Open **plant07_p01_pump** and select **pump**.
2. In the catalogue, double-click **Features → Formula**: a block is added after `pump`, its
   input wired to `pump.out`.
3. **Block id** `low_flow`, **Formula** `[Volume Flow RateRMS] < 31`. **Save**.

![A Formula block on the pump's channels](images/03_01_formula.png)

A formula reads the input's values by name. Names with spaces go in brackets, so
`[Volume Flow RateRMS]`; `x` is the first value and `x0`, `x1`, … the values by position. It has
`+ - * / % ^`, comparisons (1 when true, 0 when false), `and`, `or`, `not`, and the functions
`abs`, `sqrt`, `exp`, `log`, `min`, `max`, `clamp(x, lo, hi)`, `if(c, a, b)` and more. Its
**value** output is the result, its **alarm** output is active while the result is not 0.

4. Make a typo on purpose: `[Volume Flow Rate] < 31`, **Save**.

![A misspelt name: where, and what the input has](images/03_02_formula_error.png)

**What you should see:** under the pipeline *unknown name 'Volume Flow Rate' at column 2; the
input has: Accelerometer1RMS, …*. The formula is checked when the pipeline loads, never in the
middle of a run. Correct it.

> **Why:** the formula is parsed once, when the pipeline is loaded, into a small program; at every
> step it runs without allocating memory, so it is safe in the real-time loop. The same C++ runs
> on Windows and on QNX.

## 3.2 Latch it and give it an LED

1. Select **low_flow** and add **Detect → Threshold alarm**: `rule`, input `low_flow.value`,
   **Threshold** `0.5`, **Frames to raise** `2`, **Latch** on. **Save**.
2. Add **Output → GPIO output**: `rule_led`, input `rule.alarm`, **GPIO** `24`, **Function**
   `low flow LED (blue)`. **Save**.

![The rule latches an alarm on its own LED](images/03_03_rule_outputs.png)

![The data flow with the rule](images/03_04_flow.png)

## 3.3 Run it on QNX

1. **Live**, **Run on** the QNX 8.0 target, **Deploy and run**, then **Start feed**.

![The rule fires in the valve fault](images/03_05_rule_live.png)

**What you should see:** the AI's short false advisory about 48 s in, then its advisory, and
about 63 s in the low-flow rule: GPIO24 lights and stays on. In this recording the flow drops
below 31 only during the valve fault, so the rule never raises a false alarm. A rule that knows
the machine and a model that knows the data complement each other.

## 3.4 Tune it while it runs

The threshold is a *tunable* parameter: it can change on the running loop, without a redeploy.
Note what it acts on: the formula's output, 1 while the flow is below 31 and 0 otherwise. A
threshold above 1 therefore switches the rule off, and 0.5 switches it on again.

1. **Deploy and run** again and **Start feed**. Before the valve fault (about 55 s in), set the
   threshold to 2: in Studio, **Tune while running** on the Live page, `rule · threshold`, `2`,
   **Apply**. Or on the target, through the runtime's resource manager:

   ```sh
   /data/signallab/bin/signallab-ctl set rule threshold 2
   /data/signallab/bin/signallab-ctl status
   ```

   **What you should see:** the valve fault comes and the AI advisory lights GPIO22, but GPIO24
   stays off: the rule cannot fire.
2. While the flow is still low (the fault lasts until about 97 s), set it back:

   ```sh
   /data/signallab/bin/signallab-ctl set rule threshold 0.5
   ```

   **What you should see:** two rows later the rule fires, and GPIO24 lights and stays on
   (latched) until you acknowledge it.

> **Why (QNX):** `signallab-ctl` sends a `devctl()` to `/dev/signallab/ctl`, a path that the
> running `signallab-runtime` serves as a QNX resource manager. The loop picks the new value up
> at its next step; it never waits for the command.

## What you learned

- The **Formula** block turns your own rule into a value and an alarm, checked when it loads and
  run without allocating, the same on Windows and QNX.
- A rule, a latch and an output make a protection of your own on the virtual I/O board.
- Tunable parameters change on the running loop through `devctl()`.

Next: [4. Your own QNX program](04-your-own-qnx-program.md): build a QNX program with `qcc`
that watches the running monitor.
