# Apple IIe TCP debugger

This guide covers the commands in [cmd_brkpoint.c](../core/debugger/cmd_brkpoint.c)
and the console behavior that scripts need to use them. The debugger controls
the emulated 65C02, not the Linux host process. It is an interactive text
interface, not a versioned RPC API.

## Start and connect

Build the emulator as described in the [README](../README.md), then start it:

```sh
./build/apple_emulator --network
```

For a headless run, prefix that command with `SDL_VIDEODRIVER=dummy`. For
experiments that run guest programs, use disposable disk images if the guest
may write to them.

Connect to IPv4 **`127.0.0.1:2555`**. For a manual session, use
`nc 127.0.0.1 2555`. Although the code calls it a Telnet console, it uses
plain TCP with no Telnet negotiation, authentication, or encryption. Scripts
should use a raw TCP socket. Keep the listener local and use only trusted clients.
`--network` also enables a separate DMA listener on port 15500; it does not
accept the commands in this guide.

The emulator accepts a connection on a roughly one-second poll. A TCP
connection can succeed before the first prompt arrives. Allow a few seconds
for it and wait for the prompt instead of assuming connection means ready.

## Wire protocol for scripts

| Item | Current behavior |
|---|---|
| Initial state | New connections enter command mode with echo off. Connecting does not stop the CPU. |
| Prompt | `/> ` (including the trailing space), sent as the bytes `\r\n/> `. There is no newline after the space. |
| Request | Send a single ASCII command followed by `\r`. The console also recognizes LF and CRLF, but a single CR avoids ambiguity with consecutive terminators. |
| Input limit | At most 127 bytes before the terminator. Use lowercase command and subcommand names, a single space between tokens, and no leading or trailing whitespace. |
| Output | Replies mix LF and CRLF, with blank lines around prompts. Buffer until a full prompt is present, then split the preceding text into lines. A TCP read can contain part of a line, several lines, or several prompts. |
| Errors | Unknown commands and many invalid arguments produce only another prompt, not a structured error. Check for the expected output and verify state changes when possible. |
| Sessions | Use one controlling connection. Breakpoints, traps, and CPU state are shared. Disassembly, soft-switch dumps, and stop records are broadcast; the prompt that accompanies an asynchronous stop goes to the currently selected controlling client. |

Send one command at a time; don't pipeline execution commands. In particular:

- **A prompt means the console is ready, not that the CPU is stopped.** A
  stop is indicated by the register record described below.
- `pause` completes in its own command response. Accepted `step` and `next`
  requests leave command mode until the stop callback restores it. Ordinary
  input received in the meantime is discarded, not
  queued. If you know the console is still out of command mode, a single
  raw Escape byte (`0x1B`, without a newline) restores its prompt. Escape
  alone does **not** stop or resume the CPU. Don't send it into a normal
  command prompt.
- Make reads time-bounded and preserve bytes past each prompt for the next
  response. The server retries unsent output for up to 50 ms per write. A
  timeout or write error disconnects that client instead of sending a prompt
  after a partial reply. Treat EOF before the expected prompt as an incomplete
  response; do not blindly resend execution commands after a timeout. Drain
  verbose trace output promptly so the emulator does not have to wait for the
  socket.

## Command reference

In the syntax below, `$` is literal. Addresses and byte values are
hexadecimal (`$305` or `$0305`, `$2A`); counts and breakpoint indexes are
decimal.

| Command | Effect and reply |
|---|---|
| `help` | Lists registered command names. |
| `echo on` / `echo off` | Changes input echo for this connection. `echo` alone reports `Echo ON` or `Echo OFF`. Keep echo off for scripts. |
| `brk help` | Lists the breakpoint subcommands. |
| `brk add $ADDR` | Allocates the first free execution-breakpoint slot and reports `New breakpoint INDEX: $ADDR`. |
| `brk list` | Lists occupied slots as `INDEX: $ADDR`, one per line in index order. An empty table produces no breakpoint lines. |
| `brk del INDEX` | Clears a slot. Use a single decimal digit `0` through `7`; there is no confirmation text. Verify with `brk list`. |
| `trap state [NEW_STATE]` | Reports `Trap state: on` or `Trap state: off`. Passing `on` or `off` enables or disables matching without deleting rules. |
| `trap list` | Lists all installed traps, even when matching is off. Each line shows the access type, address, and optional value filter. |
| `trap read $ADDR [$VALUE]` | Stops after a CPU data read from `$ADDR`. If `$VALUE` is given, only that returned byte matches. Excludes instruction fetches. |
| `trap write $ADDR [$VALUE]` | Stops after a CPU write to `$ADDR`. If `$VALUE` is given, only that byte on the bus matches. |
| `trap clear $ADDR` | Removes the trap at `$ADDR`, whether it watches reads or writes. |
| `pause` | Stops at the current instruction boundary without executing the next instruction. Returns a stop record and prompt immediately. Repeating it does not advance the CPU. |
| `status` | Reports `Status: STATE PC=$ADDR cycles=N` and a prompt without changing execution state. |
| `softsw` | Lists current soft-switch values as `SW_NAME = N`, one per line. It does not read live I/O or change any switches. |
| `step` | From a debugger stop, executes one instruction and returns a stop record and prompt. If not stopped, replies `Error: CPU is not stopped`. |
| `next` | Same as `step`, including at `JSR`. It does not step over subroutines. |
| `cont` | Resumes normal execution with breakpoints enabled. Returns an immediate prompt. A later stop produces a separate record and prompt. |
| `trace cycles COUNT` | Runs for `COUNT` emulated CPU cycles, with disassembly and pre-instruction registers, then stops at an instruction boundary. |
| `trace run COUNT` | Runs to the same cycle limit without disassembly. Reports the cycle count and final registers when it stops. |
| `dump $ADDR COUNT` | Shows 1–256 bytes in aligned 16-byte hex rows. It never reads live I/O; unavailable bytes appear as `??`. The range must not wrap past `$FFFF`. |
| `dump help` | Prints the `dump` syntax. |
| `disasm $ADDR COUNT` | Disassembles up to `COUNT` instructions without reading live I/O or changing slot selection. |
| `disasm help` | Prints the `disasm` syntax. |
| `peek $ADDR` | Reads one byte through the live guest bus. Reply: `$ADDR: HH`. Reading an I/O register can have side effects. |
| `poke $ADDR $VALUE` | Writes one byte through the live guest bus. Reply on success: `$ADDR <- $HH`. `$VALUE` must fit in one byte. ROM writes are refused. |
| `spoof $KEY` | Queues one hexadecimal key byte (`$00`–`$FF`) for the guest keyboard. Success returns only the normal prompt. |
| `zpg16 $ZZ` | Reads a little-endian pointer from main RAM. Reply: `zpg16 = $hhhh`. |
| `zpg16 ind $ZZ` | Dereferences that pointer in main RAM for one byte. Reply: `zpg16 (ind) = $hh`. |
| `zpg16 help` | Lists both zero-page forms. |
| `exit` | Closes this console connection, not the emulator. A final prompt can precede EOF. It does not resume the CPU or clear breakpoints. |

### Execution control and breakpoints

Start a controlled session with `pause` and consume its stop record and
prompt before using `step` or `next`. `pause` is idempotent; use it to inspect
the current disassembly and full registers again without advancing the guest.

`status` reports one line, for example `Status: stopped PC=$2000 cycles=716`.
The states are `running` (including host-clock throttling), `stopped`
(a debugger halt), and `stepping` (one pending step). `PC` is the current
16-bit program counter, and `cycles` is the total emulated CPU cycle count
since reset, in decimal modulo `2^32`. A running result is a snapshot; execution
can advance by the time the client receives it.

- Breakpoints compare against the **16-bit CPU program counter**, not a
  particular bank, file offset, or symbol. They stop **before** the
  instruction at the address executes. They are persistent until deleted
  or the guest CPU resets. There are eight slots, shared by all clients.
- Use `$0001` through `$FFFF`. `$0000` is the empty-slot marker and cannot
  be managed as a normal breakpoint. Duplicate entries are possible; avoid
  them. A full table gives no `brk add` success line. Use the returned slot
  number and verify it with `brk list`.
- `cont` at a PC that still has a breakpoint can stop immediately at the
  same PC. To pass it, `step` once before continuing, or remove **all**
  entries at that PC if you no longer need them.
- `pause`, `cont`, an accepted `step`/`next`/`trace`, a successful `brk add`,
  `brk del`, a successful `trap read`/`write`, and `trap state on` select
  the client that gets future stop prompts.
  `exit` clears that selection if it belongs to the disconnecting client;
  the CPU, breakpoints, and traps remain as they were.

### Cycle-limited execution: `trace cycles` and `trace run`

For example, `trace cycles 20` resumes the guest and prints one disassembly
line per instruction, with the register values before the instruction runs.
`trace run 20` resumes for the same budget without any disassembly, including
at the stop. In both modes `COUNT` is a decimal CPU cycle count from `1` to
`4294967295`, not an instruction count or a wall-clock duration.

The CPU stops at the first instruction boundary at or past the cycle limit.
The last instruction can take the total over the requested count; interrupt
entry cycles count as well. If a breakpoint, trap, or `pause` stops the CPU
before the limit, the trace ends early. `cont` or a guest reset cancels any
outstanding budget. A second `trace` request while one is running is rejected.

When started from a debugger stop, either trace mode executes the instruction
at the stop PC even if a breakpoint is installed there. The breakpoint is
still active and can stop the trace if execution returns to that address.

As with `cont`, an accepted trace returns an immediate prompt. Its later
stop frame contains `Trace complete: N cycles (requested COUNT)` or
`Trace interrupted: N cycles (requested COUNT)`, followed by the final
registers and another prompt. Trace stops do not disassemble the next
instruction. For a script using the client below, consume the immediate
prompt with `debug.command("trace run 1000")`, then wait for the stop with
`stopped(debug.frame(timeout=20))`.

### Memory access traps

Traps are watchpoints on the CPU's 16-bit guest bus address, regardless of
the current memory bank. Read traps observe the returned byte; write traps
observe the byte the CPU attempted to write, even if a device or read-only
mapping ignores it. The optional value is hexadecimal (`$00`–`$FF`).

- CPU data accesses to memory-mapped I/O, indirect pointers, and the stack
  can trigger traps. Opcode and instruction operand fetches do not.
  `dump`, `disasm`, `peek`, `poke`, and separate DMA accesses do not count
  as CPU accesses.
- The instruction completes and its side effects are committed before the
  stop. If more than one access matches during that instruction, only the
  first is reported. `cont` does not replay the access.
- There are 16 addresses total across read and write traps. Setting a rule
  on an existing address replaces it, including its access type and value
  filter, without consuming another slot. A new address on a full table
  returns `Error: trap table is full (16 addresses)`.
- Traps start enabled. `trap state off` suspends matching without removing
  rules or disabling execution breakpoints. A CPU reset clears the rules
  and restores the enabled state.

Setup, removal, and state changes return their own prompt. Example:

```text
/> trap write $0400 $C1
Trap set: write $0400 = $C1
/> trap list
write $0400 = $C1
/> trap state
Trap state: on
/> trap clear $0400
Trap cleared: $0400
```

`trap list` prints one rule per line in the form `read $ADDR` or
`write $ADDR = $VALUE`; the value suffix appears only for filtered traps.
An empty list returns only the prompt. Use addresses, not row positions,
when removing rules.

### Stop records

Outside a cycle-limited trace, an execution breakpoint, a trap, `pause`,
`step`, or `next` prints the disassembly for the **stop PC**, then one
register line and a prompt on the controlling connection. Example
(spacing and values can vary):

```text
 $2002: A9 2A   LDA #$2A     ;
  A=00 X=00 Y=00 SP=01FC PS=34 PC=2002
/>
```

The actual prompt has a trailing space. `A`, `X`, `Y`, and `PS` are two hex
digits; `SP` and `PC` are four. `SP` is displayed as a stack address and
`PS` is the processor-status byte. `PC` is where execution stopped, not
the address of the last instruction executed. After a step or trap, the
disassembly normally shows the *next* instruction.

A trap adds a line before the disassembly, for example
`Trap hit: write $0400 = $C1 at PC=$2000`. Here `$2000` is the address
of the instruction that made the access, not necessarily the stop PC in
the register line. After `cont`, this line arrives with the later stop
frame, not with the immediate command prompt.

Single-step and continuous execution share the same instruction retirement
path. A step reports committed status flags and includes normal interrupt
handling: if an interrupt was taken at that boundary, the stop PC can be
the interrupt handler entry. Guest video and other cycle-driven work do not
advance while paused. Comparing runs still requires the same initial state
and external inputs, including keyboard, mouse, wall-clock device reads,
and any writes by a separate DMA client.

### Safe inspection: `dump` and `disasm`

`dump $305 32` shows exactly 32 byte positions, from `$0305` through `$0324`.
The first row starts with the requested address but leaves blank columns
before it. Subsequent rows start on 16-byte boundaries. For example, if
these bytes are all zero:

```text
/> dump $305 32
$0305:                00 00 00 00 00 00 00 00 00 00 00
$0310: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
$0320: 00 00 00 00 00
```

`dump` uses the CPU's current read mapping without dispatching I/O reads or
changing slot selection. Each address in the `$C000`–`$C0FF` I/O page is
shown as `??`; that token counts as one byte position, not a zero byte.
Stop the CPU first if you need a snapshot across multiple commands, and
don't interleave guest-memory writes from other clients.

Use `disasm $0200 4` for up to four **instruction** rows:

```text
 $ADDR: BYTE [BYTE [BYTE]]    MNEMONIC [OPERAND] ; [COMMENT]
```

`disasm` and the automatic disassembly at a stop use the same safe read path
as `dump`, including for indirect-operand annotations. Unavailable bytes
appear as `??`; an unavailable indirect target is not shown as an address.
Disassembly stops when the next row would start past `$FFFF`.

If you're updating a script written for the older console, replace
`dump $ADDR COUNT` with `disasm $ADDR COUNT` for instruction output, and
replace `peek $ADDR COUNT` with `dump $ADDR COUNT` for passive byte reads.

### Inspecting soft switches: `softsw`

Send `softsw` with no arguments to inspect the emulator's stored soft-switch
state without accessing live I/O. It reports RAM banking, slot ROM selection,
video mode, and other switch values. For example, the output might include:

```text
SW_RAMRD = 0
SW_RAMWR = 1
SW_MEMPAGE = 0
```

Values are decimal: `0` and `1` mean off and on for flags, while `SW_MEMPAGE`
is the selected auxiliary RAM page index. Scripts can match lines by switch
name and read until the next prompt. `softsw` does not pause the CPU; use
`pause` first to compare the switch state with a subsequent `dump` or
`disasm` before guest code can change it.

### Live bus access: `peek` and `poke`

These are real guest bus accesses, even while the CPU is stopped. Use
`dump` or `disasm` if you want to observe without altering device state.

```text
/> poke $0305 $2A
$0305 <- $2A
/> peek $0305
$0305: 2A
```

`peek` performs one live read. For example, reading the keyboard strobe at
`$C010` can clear it. `poke` performs one live write without doing a readback;
I/O writes may operate a soft switch or send data to a peripheral rather than
store the supplied value. Read and write banking can differ. `poke` honors
the current write mapping, including write-enabled language-card RAM, and
returns `Error: $ADDR is read-only` for protected ROM instead of patching it.

### Injecting a guest keystroke: `spoof`

`spoof $41` queues `A`; `spoof $0D` queues Return. The byte goes directly
into the guest keyboard FIFO, without SDL key translation or modifier
handling. You can queue keys while paused without advancing the CPU.

The guest reads queued keys in order through `$C000` and acknowledges each
key through `$C010`. The keyboard sets bit 7 when a key is ready, so
normally send a seven-bit Apple II key code. A live `peek $C000` can latch
a queued key; `dump` and `disasm` leave the queue alone.

The queue holds eight pending bytes, shared with normal keyboard input.
An accepted command returns only the prompt, not confirmation that the
guest has read the key. If the queue is full, the command replies
`Error: keyboard buffer is full` and does not enqueue the byte. Invalid
arguments return `Usage: spoof $key`.

### Zero-page pointers

`zpg16` is different: it bypasses the CPU map and uses backing **main
RAM**. In these formulas `ZZ` is masked to eight bits:

```text
pointer = main_ram[ZZ] | (main_ram[ZZ + 1] << 8)
zpg16 $ZZ       -> pointer
zpg16 ind $ZZ   -> main_ram[pointer]
```

For example, with `$34` at `$0020`, `$12` at `$0021`, and `$AB` in main
RAM at `$1234`, `zpg16 $20` replies `zpg16 = $1234` and
`zpg16 ind $20` replies `zpg16 (ind) = $ab`. At `$FF`, this command
reads the high byte from `$0100`, **not** `$0000`. An indirect read of
`$C000` through this command reads the backing RAM byte, not the keyboard
soft switch.

This console has no register-set command, dedicated bank selector, or
conditional execution breakpoints.

## Automation patterns

**Run to a known address.** Pause first, then `brk add $ADDR` and verify the
returned index with `brk list`. Send `cont`, consume its immediate prompt,
then wait for a *second* frame containing the stop registers. Check `PC`;
another breakpoint may have fired first. Delete any temporary entry and
check the list. If the wait times out, the CPU may still be running.

**Run until a memory access.** Pause, set `trap read $C000` or
`trap write $0400 $C1`, and check `trap state`. Send `cont`, consume its
immediate prompt, and then wait for a stop frame. Match the `Trap hit:`
line to your rule; an execution breakpoint could stop the CPU first.
Use `trap clear $ADDR` when you no longer need the rule.

**Step over a subroutine.** If stopped at a known `JSR`, place a temporary
breakpoint at its return address (the instruction after the three-byte
`JSR`), then run as above. This is a plain execution breakpoint: other
control flow can reach that address, and a routine that never returns will
not hit it. `next` itself single-steps into the call.

**Build an execution log.** Record the stop PC and registers, optionally
capture a short disassembly and relevant zero-page pointers, then single-step
or run to the next breakpoint. Preserve raw frames for diagnosis, and
record the emulator build and guest disk/ROM versions.

### Python 3 example

The example uses a standard-library socket. It pauses a local emulator,
dumps 16 bytes from an unaligned RAM address, then steps once. It leaves the
CPU stopped when closing the console.

```python
import re
import socket
import time

PROMPT = b"\r\n/> "
REGISTERS = re.compile(
    r"\s*A=(?P<A>[0-9A-Fa-f]{2}) X=(?P<X>[0-9A-Fa-f]{2}) "
    r"Y=(?P<Y>[0-9A-Fa-f]{2}) SP=(?P<SP>[0-9A-Fa-f]{4}) "
    r"PS=(?P<PS>[0-9A-Fa-f]{2}) PC=(?P<PC>[0-9A-Fa-f]{4})"
)
HEX_BYTE = r"(?:[0-9A-Fa-f]{2}|\?\?)"
DUMP_ROW = re.compile(rf"\$([0-9A-Fa-f]{{4}}): +({HEX_BYTE}(?: {HEX_BYTE}){{0,15}})")


class Console:
    def __init__(self, sock):
        self.sock = sock
        self.buffer = bytearray()

    def frame(self, timeout=5):
        deadline = time.monotonic() + timeout
        while True:
            end = self.buffer.find(PROMPT)
            if end != -1:
                body = bytes(self.buffer[:end])
                del self.buffer[:end + len(PROMPT)]
                return body.decode("ascii")
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError("debugger prompt not received")
            self.sock.settimeout(remaining)
            chunk = self.sock.recv(4096)
            if not chunk:
                raise EOFError("debugger disconnected before a prompt")
            self.buffer.extend(chunk)
            if len(self.buffer) > 65536:
                raise ValueError("unframed debugger output exceeded limit")

    def send(self, command):
        request = command.encode("ascii")
        if not 1 <= len(request) <= 127 or any(b < 32 or b > 126 for b in request):
            raise ValueError("expected one printable debugger command")
        self.sock.settimeout(5)
        self.sock.sendall(request + b"\r")

    def command(self, command):
        self.send(command)
        return self.frame()


def stopped(frame):
    for line in frame.splitlines():
        match = REGISTERS.fullmatch(line)
        if match:
            return {name: int(value, 16) for name, value in match.groupdict().items()}
    raise ValueError(f"prompt arrived without a CPU stop record: {frame!r}")


def dump_bytes(console, address, count):
    if not 0 <= address < 0x10000 or not 1 <= count <= min(256, 0x10000 - address):
        raise ValueError("invalid dump range")
    frame = console.command(f"dump ${address:04X} {count}")
    data = []
    for line in frame.splitlines():
        if not line.strip():
            continue
        match = DUMP_ROW.fullmatch(line)
        if not match or int(match[1], 16) != address + len(data):
            raise ValueError(f"unexpected dump row: {line!r}")
        tokens = match[2].split()
        remaining_on_row = 16 - ((address + len(data)) % 16)
        if len(tokens) != min(remaining_on_row, count - len(data)):
            raise ValueError(f"incomplete or misaligned dump row: {line!r}")
        data.extend(None if token == "??" else int(token, 16) for token in tokens)
    if len(data) != count:
        raise ValueError(f"expected {count} byte positions, received {len(data)}")
    return data


with socket.create_connection(("127.0.0.1", 2555), timeout=5) as sock:
    debug = Console(sock)
    debug.frame()                         # Initial prompt
    before = stopped(debug.command("pause"))
    print(f"Stopped at ${before['PC']:04X}")
    print(" ".join("??" if byte is None else f"{byte:02x}" for byte in dump_bytes(debug, 0x0305, 16)))
    after = stopped(debug.command("step"))
    print(f"Next PC: ${after['PC']:04X}")
    debug.send("exit")
    while sock.recv(4096):                 # EOF, not a prompt, completes exit
        pass
```

For a run-to script with an installed breakpoint, use
`debug.command("cont")` for the immediate prompt, followed by
`stopped(debug.frame(timeout=20))` for the later stop. If both frames arrive
in a single TCP read, the reader keeps the second one buffered.

## Additional documents for advanced debugging

These are proposed companion guides, not features of the current console:

| Proposed guide | What it should cover |
|---|---|
| **Apple IIe memory map and safe inspection** | Main/aux RAM, language-card banks, ROM and slot selection, soft-switch side effects, and how to choose safe dump ranges. Define the difference between CPU-visible reads and side-effect-free snapshots. |
| **Symbols and repeatable guest debugging** | Load addresses, assembler listings and symbol maps, ProDOS/DOS entry points, stack inspection, and worked run-to/step-over sessions. Include a small disposable fixture with known PCs and memory changes. |
| **65C02 stepping, interrupts, and cycle traces** | Expected instruction/flag/interrupt behavior, known debugger discrepancies, and how to correlate CPU state with video and Disk II events. Provide reference traces for a few reproducible timing cases. |
| **Machine-readable debugger protocol design** | Version negotiation, request IDs, separate stop events with explicit reasons, structured memory and register snapshots, and possible watchpoint ranges and tracing. Include client lifecycle, permissions, and compatibility tests before exposing new commands. |

Implementation references:
[console framing and dispatch](../core/debugger/commands.c),
[breakpoint and inspection handlers](../core/debugger/cmd_brkpoint.c),
[disassembly output](../core/emulator_core/debug.c), and
[guest address mapping](../core/emulator_core/ram_ctrl.c).
