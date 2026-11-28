# UART/APB v2 — register specification

Upgrade of `fpga-portfolio/project1-uart` (v1) so firmware can use it under an RTOS: FIFOs,
level status flags, error flags, an interrupt, a sane reset baud rate, and internal loopback.
v1 offsets 0x0–0xC keep their meaning; new registers are added after them.

The testbench `hw/tb/tb_uart_apb_v2.sv` checks every rule marked **[T]**.

## Why v1 is not enough for the link

| v1 behaviour (from the code) | Consequence |
|---|---|
| `rx_valid` is a 1-cycle pulse (`uart_rx.sv` clears it every cycle) | A polling CPU almost never sees STATUS[1]; received bytes are invisible to software |
| One RX holding register, no overrun flag | A second byte silently replaces the first |
| `baud_div` resets to 0 | ~95 baud at 100 MHz until firmware writes BAUDDIV |
| Writing TXDATA while busy | Byte silently dropped (`uart_tx` only accepts `start_tx` in IDLE) |
| No interrupt | Firmware must poll faster than one byte time (11 µs at 921600) |
| Integer 16× divisor at 100 MHz | 921600 baud has −3.1 % error; use 625000 (div 10, exact) for the link |

## Interface

```systemverilog
module uart_apb #(
    parameter int ADDR_WIDTH  = 5,
    parameter int FIFO_DEPTH  = 16,   // power of two, 2..128
    parameter int DEFAULT_DIV = 54    // 100 MHz / (16 * 54) = 115 741 baud (+0.47 %)
) (
    input  logic                  PCLK, PRESETn,
    input  logic [ADDR_WIDTH-1:0] PADDR,
    input  logic                  PWRITE, PSEL, PENABLE,
    input  logic [31:0]           PWDATA,
    output logic [31:0]           PRDATA,
    output logic                  PREADY,      // may stay tied to 1
    output logic                  tx,
    input  logic                  rx,
    output logic                  irq          // NEW: level-sensitive, active high
);
```
APB3: no PSTRB/PPROT/PSLVERR. Firmware always uses 32-bit accesses.
Register side effects (pop, W1C) happen once per transfer, in the ACCESS phase
(`PSEL && PENABLE`, with PREADY high). **[T]**

## Register map (byte offsets)

| Off | Name | Access | Reset | Description |
|---|---|---|---|---|
| 0x00 | TXDATA | W | — | Write `[7:0]` pushes into TX FIFO. If the FIFO is full the byte is discarded and `TX_OVERFLOW` is set. Reads return 0. **[T]** |
| 0x04 | RXDATA | R | — | Read pops the RX FIFO: `[7:0]` = byte, `[31]` = `EMPTY` (1 = FIFO was empty, nothing popped, `[7:0]` = 0). **[T]** |
| 0x08 | STATUS | R / W1C | 0x0000_0008 | See below **[T]** |
| 0x0C | BAUDDIV | RW | `DEFAULT_DIV` | `[15:0]` 16× oversampling tick divisor: one bit = 16 × BAUDDIV PCLK cycles. 0 behaves as 1. Bits [31:16] read 0. **[T]** |
| 0x10 | CTRL | RW | 0 | `[0]` RX_IE, `[1]` TX_IE, `[2]` ERR_IE, `[3]` LOOPBACK, `[12:8]` RX_THRESH. Other bits read 0. **[T]** |
| 0x14 | ID | R | 0x5541_0002 | "UA", version 2 — lets firmware detect the peripheral at boot. **[T]** |
| others | — | R | 0 | Unmapped reads return 0; writes ignored. **[T]** |

### STATUS (0x08)

| Bit(s) | Name | Type | Meaning |
|---|---|---|---|
| 0 | TX_BUSY | level | Transmit shifter active (same as v1) |
| 1 | RX_AVAIL | level | RX FIFO not empty (v1's `rx_valid` position, now a level) |
| 2 | TX_FULL | level | TX FIFO full |
| 3 | TX_IDLE | level | TX FIFO empty **and** shifter idle (everything sent) |
| 4 | RX_OVERRUN | sticky, W1C | A byte arrived while the RX FIFO was full; that byte was discarded, FIFO contents kept |
| 5 | TX_OVERFLOW | sticky, W1C | TXDATA written while TX FIFO full; that byte was discarded |
| 6 | FRAME_ERR | sticky, W1C | Stop bit sampled low; that byte was discarded |
| 15:8 | RX_COUNT | level | Bytes in RX FIFO |
| 23:16 | TX_COUNT | level | Bytes waiting in TX FIFO (not counting the one in the shifter) |

Writing 1 to a sticky bit clears it; writing 0 leaves it unchanged. **[T]**

### Interrupt

```
irq = (RX_IE  && RX_COUNT >= max(RX_THRESH, 1))
   || (TX_IE  && TX_IDLE)
   || (ERR_IE && (RX_OVERRUN || TX_OVERFLOW || FRAME_ERR))
```
Level-sensitive: it stays high until the cause is removed (pop bytes, push a byte, W1C). **[T]**
Connect to NEORV32 `xirq_i[0]`.

### Loopback

`CTRL.LOOPBACK = 1`: the transmitter feeds the receiver internally, the `tx` pin is held high
(idle), and the external `rx` pin is ignored. Used for the boot-time self-test. **[T]**

## Implementation notes (your design choices)

- Two synchronous FIFOs (single clock: PCLK); no async FIFO needed here.
- Reuse `baud_gen`, `uart_tx`, `uart_rx`; add a `frame_err` output to `uart_rx` (it currently
  drops bad stop bits silently) and drive `start_tx` from "TX FIFO not empty and shifter idle".
- Keep the 2-flop `rx` synchronizer; with LOOPBACK the internal path can bypass it.
- Remember that a debugger reading RXDATA pops a byte.
- Fractional divider for exact 921600 is an optional extension, not required.

## Baud rates at PCLK = 100 MHz

| Baud | BAUDDIV | Actual | Error |
|---|---|---|---|
| 115200 | 54 | 115 741 | +0.47 % |
| 625000 (link default) | 10 | 625 000 | 0 % |
| 921600 | 7 | 892 857 | −3.1 % (avoid) |
