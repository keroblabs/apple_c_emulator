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
| Sessions | Use one controlling connection. Breakpoints and CPU state are shared. Disassembly and stop records are broadcast; the prompt that accompanies an asynchronous stop goes to the currently selected controlling client. |

Send one command at a time; don't pipeline execution commands. In particular:

- **A prompt means the console is ready, not that the CPU is stopped.** A
  stop is indicated by the register record described below.
- `pause`, `step`, and `next` leave command mode until the stop callback
  restores it. Ordinary input received in the meantime is discarded, not
  queued. If you know the console is still out of command mode, a single
  raw Escape byte (`0x1B`, without a newline) restores its prompt. Escape
  alone does **not** stop or resume the CPU. Don't send it into a normal
  command prompt.
- Make reads time-bounded and preserve bytes past each prompt for the next
  response. The socket output is nonblocking and has no retry or loss
  detection. Keep `dump` requests small, verify output before using it, and
  don't blindly resend `step` or `cont` after a timeout.

## Command reference

In the syntax below, `$` is literal. Use four hex digits for a 16-bit
address (`$0200`), two for a zero-page address (`$2A`), and decimal counts
and breakpoint indexes.

| Command | Effect and reply |
|---|---|
| `help` | Lists registered command names. |
| `echo on` / `echo off` | Changes input echo for this connection. `echo` alone reports `Echo ON` or `Echo OFF`. Keep echo off for scripts. |
| `brk help` | Lists the breakpoint subcommands. |
| `brk add $ADDR` | Allocates the first free execution-breakpoint slot and reports `New breakpoint INDEX: $ADDR`. |
| `brk list` | Lists occupied slots as `INDEX: $ADDR`, one per line in index order. An empty table produces no breakpoint lines. |
| `brk del INDEX` | Clears a slot. Use a single decimal digit `0` through `7`; there is no confirmation text. Verify with `brk list`. |
| `pause` | Selects this client to receive stop prompts and requests a stop at the next instruction boundary, **after executing one instruction**. The stop record and prompt are asynchronous. |
| `step` | From a debugger stop, executes one instruction and returns a stop record and prompt. |
| `next` | Same as `step`, including at `JSR`. It does not step over subroutines. |
| `cont` | Resumes normal execution with breakpoints enabled. Returns an immediate prompt. A later stop produces a separate record and prompt. |
| `dump $ADDR COUNT` | Disassembles up to `COUNT` rows from `$ADDR`, showing the raw bytes for each displayed row. `COUNT` is a positive **decimal instruction count**, not a byte count. |
| `dump help` | Prints the `dump` syntax. |
| `zpg16 $ZZ` | Reads a little-endian pointer from main RAM. Reply: `zpg16 = $hhhh`. |
| `zpg16 ind $ZZ` | Dereferences that pointer in main RAM for one byte. Reply: `zpg16 (ind) = $hh`. |
| `zpg16 help` | Lists both zero-page forms. |
| `exit` | Closes this console connection, not the emulator. A final prompt can precede EOF. It does not resume the CPU or clear breakpoints. |

### Execution control and breakpoints

Start a controlled session with `pause` and wait for its stop record before
using `step` or `next`. Those two commands don't select a controlling client
on their own. `pause` is **not idempotent**: if the CPU is already stopped,
it executes one more instruction. There is no separate `regs` or
`status` command; retain the register record from the most recent stop.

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
- `pause`, a successful `brk add`, and `brk del` select the controlling
  client that gets the stop prompt. Do not rely on reconnecting mid-run
  or on `exit` safely detaching a controlling client from future stops.
  Keep the connection open for the debugging run. If the script owns the
  emulator, shut the emulator down before discarding an active session.

### Stop records

On an execution breakpoint, `pause`, `step`, or `next`, the console prints
the disassembly for the **stop PC**, then one register line, then a prompt
on the controlling connection. Example (spacing and values can vary):

```text
 $2002: A9 2A   LDA #$2A     ;
  A=00 X=00 Y=00 SP=01FC PS=34 PC=2002
/>
```

The actual prompt has a trailing space. `A`, `X`, `Y`, and `PS` are two hex
digits; `SP` and `PC` are four. `SP` is displayed as a stack address and
`PS` is the processor-status byte. `PC` is where execution stopped, not
the address of the last instruction executed. After a step, the disassembly
normally shows the *next* instruction. The text has no stop reason, cycle
count, or breakpoint index, so correlate the reported PC with the intended
command and your breakpoint list.

**Status-flag caveat:** the [CPU core](../core/emulator_core/cpu.c) keeps
some flags in temporary state during instruction execution. A single-step
stop can skip write-back of N, V, Z, and C to `PS`. Don't rely on `PS` from
a step, or on stepping through a flag-dependent sequence behaving exactly
like normal execution. Run to a breakpoint past that sequence to inspect
it under normal execution.

### Reading guest memory

`dump $0200 4` asks for four disassembly rows starting at `$0200`. Each row
has this shape:

```text
 $ADDR: BYTE [BYTE [BYTE]]    MNEMONIC [OPERAND] ; [COMMENT]
```

For memory examination, parse the leading `$ADDR:` and the one to three
two-digit hex byte tokens that follow it. The mnemonic, operands,
annotations, and padding are for display. In particular, row boundaries
follow the current disassembler, so don't use row count or the printed
mnemonic to infer what the live CPU executed. Row generation stops before
starting a row at `$FFFF`.

To collect a byte range in ordinary RAM:

1. Stop the CPU so guest code doesn't change memory between commands.
2. Use small `dump` requests. Require that the first row starts at the
   requested address and that each subsequent row starts immediately after
   the bytes printed on the previous row.
3. If you need more data, start the next request at the last row's address
   plus the number of byte tokens on that row. Trim any excess bytes at the
   end of the range.

`dump` uses the CPU's **current read mapping**, including soft switches,
RAM banking, and ROM selection. It is **not a side-effect-free memory peek**:
the disassembler fetches the opcode and the next two bytes, even for
shorter rows. Keep reads (including lookahead) away from memory-mapped I/O,
especially `$C000`–`$C0FF`. A stop's automatic disassembly uses the same
read path; prefer breakpoints in normal code.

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

This console has no raw memory block command, memory-write or register-set
command, bank selector, watchpoints, conditional breakpoints, or trace
stream.

## Automation patterns

**Run to a known address.** Pause first, then `brk add $ADDR` and verify the
returned index with `brk list`. Send `cont`, consume its immediate prompt,
then wait for a *second* frame containing the stop registers. Check `PC`;
another breakpoint may have fired first. Delete any temporary entry and
check the list. If the wait times out, the CPU may still be running.

**Step over a subroutine.** If stopped at a known `JSR`, place a temporary
breakpoint at its return address (the instruction after the three-byte
`JSR`), then run as above. This is a plain execution breakpoint: other
control flow can reach that address, and a routine that never returns will
not hit it. `next` itself single-steps into the call.

**Build an execution log.** Record the stop PC and registers, optionally
capture a short disassembly and relevant zero-page pointers, then single-step
or run to the next breakpoint. Preserve raw frames for diagnosis, and
record the emulator build and guest disk/ROM versions. Use normal execution
with breakpoints for flag-sensitive sequences.

### Python 3 example

The example uses a standard-library socket. It pauses a local emulator,
reads instruction-byte columns from ordinary RAM, then steps once. It
leaves the CPU stopped when closing the console.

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
ROW = re.compile(r"^\s*\$([0-9A-Fa-f]{4}):\s+((?:[0-9A-Fa-f]{2}[ \t]+){1,3})")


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


def dump_bytes(console, address, rows):
    frame = console.command(f"dump ${address:04X} {rows}")
    lines = [line for line in frame.splitlines() if line.strip()]
    if len(lines) != rows:
        raise ValueError(f"expected {rows} dump rows, received {len(lines)}")
    data = bytearray()
    for line in lines:
        match = ROW.match(line)
        if not match or int(match[1], 16) != address + len(data):
            raise ValueError(f"unexpected dump row: {line!r}")
        data.extend(bytes.fromhex(match[2]))
    return bytes(data)


with socket.create_connection(("127.0.0.1", 2555), timeout=5) as sock:
    debug = Console(sock)
    debug.frame()                         # Initial prompt
    before = stopped(debug.command("pause"))
    print(f"Stopped at ${before['PC']:04X}")
    print(dump_bytes(debug, 0x0200, 4).hex(" "))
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
| **Machine-readable debugger protocol design** | Version negotiation, request IDs, separate stop events with explicit reasons, safe raw memory and register snapshots, and possible watchpoints and tracing. Include client lifecycle, permissions, and compatibility tests before exposing new commands. |

Implementation references:
[console framing and dispatch](../core/debugger/commands.c),
[breakpoint and inspection handlers](../core/debugger/cmd_brkpoint.c),
[disassembly output](../core/emulator_core/debug.c), and
[guest address mapping](../core/emulator_core/ram_ctrl.c).
