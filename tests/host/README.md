# FreeJoy input and SimHub host tests

Run `make check` in this directory with a C11 compiler. On Windows use
`mingw32-make check CC=gcc`. To enable memory and undefined-behaviour checks
on Linux, run

```sh
make check CFLAGS="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all"
```

The tests compile the production sources and substitute GPIO, clock, flash,
CDC replies and the LED DMA interface. They cover the 1.7.3 configuration
layout, first samples, reversals, contact bounce, invalid transitions, axis
limits, Shift, button pulses, scan selection, segmented and corrupt SimHub
messages, busy endpoints and replacement of queued frames.

## Board checks before release

1. Read the device and save a .cfg backup. The USB bootloader can erase the
   configuration pages. Load the backup after flashing.
2. With the same encoder, try GPIO, a button matrix and a shift register.
   Test 1x, 2x and 4x at 500 µs encoder polling and 2500 µs button polling.
   Compare counts against complete quadrature cycles in both directions.
   Check Shift, direction reversal and the individual press timers.
3. For an axis, verify that the count follows rotation immediately. For HID
   buttons, record separate press/release reports. Each encoder queues at most
   four waiting events and drops events older than 250 ms to limit backlog.
4. Send telemetry to a 50-LED strip and repeatedly interrupt the stream.
   Verify that the last complete frame stays visible and that short button
   presses and the next valid frame are received. Check both supported LED types.
5. Use a logic analyzer on a spare GPIO or a debugger cycle counter to
   measure worst-case TIM2 execution time and main-loop latency under load.
   Check the 500 µs tick budget with all inputs, ADC and USB active.

Host tests cannot measure contact noise, interrupt jitter or DMA waveform timing.
