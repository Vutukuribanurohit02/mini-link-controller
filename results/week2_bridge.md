# Week 2 — STM32 bridge on hardware (laptop → STM32 → FPGA → STM32 → laptop)

Measured 2026-11-28. B-L4S5I-IOT01A running `stm32/bridge` (80 MHz, register-level CMSIS),
wired to the Nexys A7 JA port: JA1 (FPGA TX) → D0, JA2 (FPGA RX) ← D1, JA GND — GND.
FPGA running the Week 1 echo firmware at 625000 baud. Laptop side: `mlc bridge` over the
ST-LINK virtual COM port (COM4, 921600). Fault injection off.

    $ mlc bridge ping --port COM4
    bridge firmware 1.0.0 on COM4

    $ mlc bridge echo --port COM4 --bytes 1048576
    echo test: PASS - sent 1048576, received 1048576, byte errors 0, 31498 ms (33.3 kB/s, 333 kbit/s on the wire)
    bridge: to FPGA 1048576 B (ovr 0, fe 0, ring_full 0); to laptop 1048576 B (ovr 0, fe 0, ring_full 0)

    FPGA: [stats] rx=1048576 tx=1048576 ovr=0 ferr=0 txovf=0 swdrop=0 irq=738806

- 1 MiB round trip through four UART hops with **0 byte errors**; 0 overruns, framing errors or
  ring overflows on either the STM32 or the FPGA.
- Bridge firmware: 2,648 bytes.
- Throughput 33.3 kB/s = 53 % of the 625 kbaud line. The limit is the host test, not the link:
  it keeps only 1 KiB in flight and each round trip includes Windows USB-serial latency. The
  link protocol's sliding window is what addresses this; this number is the "before".
- FPGA interrupts: 738,806 for 1 MiB each way (0.70 per byte; RX threshold 1).

The first attempt failed (1 byte back, with a framing error) because the FPGA had lost power and
its bitstream; after reprogramming and re-uploading the firmware the run passed unchanged.

![Setup: Nexys A7 (top) and B-L4S5I-IOT01A bridge (bottom); teal/red = JA1/JA2 to D0/D1, white = GND to GND](../docs/media/week2_bridge_setup.jpg)

![Bridge echo: 1 MiB, PASS, 0 errors on every counter](../docs/media/week2_bridge_echo.png)
