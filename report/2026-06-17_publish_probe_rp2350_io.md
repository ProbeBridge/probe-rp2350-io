# probe-rp2350-io Publish Report

## Repository State

- Local project directory is being renamed from `RP2350` to `probe-rp2350-io`.
- Target remote repository: `ProbeBridge/probe-rp2350-io`.
- Push transport should use SSH key authentication:
  `git@github.com:ProbeBridge/probe-rp2350-io.git`

## Technical Baseline

- SWDIO: IO21.
- SWCLK: IO22.
- NRST: IO27, with IO26 pull-up assist through 1 kOhm.
- Debug marker: IO16 / CH15.
- Logic-analyzer convention: CH6=SWCLK, CH7=SWDIO, CH15=marker.
- H750 clock init: HSI64 -> PLL1 480 MHz.
- Read burst baseline: 5-cycle PIO read transaction, effective 30 MHz at RP2350 `clk_sys=150 MHz`.
- Latest functional commit before publishing: `b369799 Raise H750 read burst to 30MHz`.

## Publishing Notes

- `capture/` contains many large historical captures and generated logs. The current publish commit does not add new capture files.
- Build output remains under `build/` and should stay untracked.
- README has been updated for the new repository name, current wiring, and the current HID runner flow.
- TODO has been added with the next timing and repository-cleanup tasks.

## Immediate Next Step After Push

Start from the 30 MHz 5-cycle read baseline and choose one of two paths:

1. Lower-risk path: merge final DP RDBUFF into the PIO/DMA read sequence to reduce software gap.
2. Higher-ceiling path: prototype 4-cycle read transaction or increase RP2350 `clk_sys`.
