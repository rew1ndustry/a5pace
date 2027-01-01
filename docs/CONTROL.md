# The control port, and a5control

A running a5pace or a5tream can be asked how it does, and told to change, while the sound goes on. `a5control` does this from a terminal. A program of your own can do the same over the control port.

## a5control

```
a5control mysong STATE
a5control headset STATUS
```

The first word says whom you talk to:

- **A space:** its folder. This goes to the a5pace that runs there.
- **A link:** the name you started it by, as in `a5tream headset`. This goes to that a5tream.

If a folder and a link have the same name, the folder wins while a space is running in it. A link started without a name is not found this way: see "Finding the port".

The reply is printed. The exit status is 0 if the command was done, and 1 if it was refused or nothing is running under that name. Without a command, a space gives its one-line state and a link its `STATUS`.

Commands for a5pace are in `SHELL.md`. `HELP` lists them for either program.

## Commands of a link

Write them in capitals. What they change lasts until the link stops, and is not saved.

| command | what it does | `both` | `send` | `hear` |
|---|---|---|---|---|
| `STATUS` | the figures, see below | yes | yes | yes |
| `MAX n` | never send faster than n kbit/s, for `send` to each listener; 0 is no limit | yes | yes | no |
| `DEPTH n` | never send more than the top n bits live, 8 to 32 | yes | yes | no |
| `IDLE n` | input under n bits for 3 s counts as idle, 0 to 32; 0 is never | yes | no | no |
| `HELP` | list the commands | yes | yes | yes |
| `QUIT` | stop, and close the store | yes | yes | yes |

A link that has both cards runs `both`, and so does one started with `--finish`.

`MAX` also limits what is filled in afterwards. `DEPTH` and `IDLE` only change the live sound: the store still gets everything.

The buffer, the cards, the store and the address of the other side cannot be changed while it runs.

## The figures

`STATUS` gives lines of `name=value`, with a space between. Read them by name and pass over those you do not know, as more may be added. A tick is 0.2 s, and a block 1/300 s.

### `both`: the line that begins `in:`

What you hear.

| name | meaning |
|---|---|
| `ticks` | ticks given out so far: the sum of `played`, `gaps`, `holds` and `waits` |
| `played` | ticks of sound |
| `gaps` | ticks of silence because nothing came in time |
| `holds` | ticks of silence put in to fill the buffer |
| `waits` | ticks of silence because there was no stream |
| `missing` | blocks of silence inside the played ticks |
| `skips` | ticks left out to catch up |
| `shifts` | times the sound was moved by whole ticks |
| `late` | ticks of which something came too late |
| `ahead`, `buffer` | ticks in the buffer now, and how many it should hold |
| `bits` | bits of the last sound that came |
| `rtt` | the line, there and back, in ms |
| `connected` | 1 while the other side is there |
| `peak`, `clips` | how loud the sound is that you hear, and how often it clipped: see "Levels and clips" |

### `both`: the line that begins `out:`

What you send.

| name | meaning |
|---|---|
| `sent` | ticks taken from the input |
| `kbit` | the speed allowed now, kbit/s |
| `depth` | bits under the peak in the last packet |
| `idle` | 1 while the input counts as idle |
| `held` | ms that packets wait on the way |
| `lost` | packets lost in a thousand |
| `cuts` | times the speed was lowered |
| `waiting` | blocks not sent yet |
| `left_out` | blocks not sent live, because they would have come too late |
| `again` | packets sent again |
| `live_bytes`, `fill_bytes` | bytes sent as live sound, and to fill in the other side's store |
| `peak`, `clips` | how loud your input is, and how often it clipped |

### `both`: the line that begins `store:`

The other side's sound in your store, in blocks.

| name | meaning |
|---|---|
| `theirs` | all blocks known of |
| `whole`, `part`, `none` | complete, lacking low bits, not here |
| `runs` | runs of the other side |
| `full` | 1: nothing is missing here that is due |
| `other_full` | 1: the other side has all of yours, and your input has ended |
| `batches` | times you asked for missing sound |
| `dropped`, `bad` | blocks the disk could not take in time, and blocks refused as damaged. Both should be 0 |
| `fault` | the system's number of the last disk error, or 0 |

### `send`

One line for the program: `ticks`, `max`, `depth`, `peak`, `clips`, and `meeting`, the state of the meeting page in quotes. Then a line for each listener, beginning `listener=`:

| name | meaning |
|---|---|
| `listener`, `at` | its short id and its address |
| `awake` | 1 while it is heard from |
| `kbit`, `arrived` | the speed allowed, and what really arrives, kbit/s |
| `bits` | bits in the last tick |
| `held`, `lost`, `cuts` | as above |
| `waiting` | bytes not sent yet |
| `ticks`, `skipped` | ticks sent, and ticks left out |
| `resent` | pieces sent again |

### `hear`

One line with the names of `in:` above, and `frames`, the samples given out, and `bad`, damaged ticks. It has no `missing`. Then `meeting`, as for `send`.

### Levels and clips

- `peak` is the highest peak of the last second, in whole dB under full scale. 0 is the top, and -200 is digital silence.
- `clips` counts the ticks (0.2 s each) in which at least 3 samples in a row were at the top on one side, since the start. One sample alone at the top is not counted, as it can be an honest peak.
- The top is that of a 16 bit card, 0.0001 dB under full scale, so it holds for 16, 24 and 32 bit cards.
- Sound that arrives with fewer than 16 bits never reaches that, so the other side's clips are then not seen.

## The protocol

- TCP, on 127.0.0.1 only. There is no password: any program on the machine can use it. To reach it from another machine, use a tunnel (`ssh -L`).
- You send one command as a line of text that ends with a newline.
- The reply is any number of lines, and then one that is exactly `OK`, or one that begins with `ERR` and says why.
- The connection stays open for the next command.
- a5pace also has `WATCH`, which turns the connection into a stream of events. a5tream has no such thing: ask for `STATUS` as often as you like.

### Finding the port

Each is a small text file with the port, a space, and the process number of the program:

- **A space:** `DIR/ctl`.
- **A link by name:** `~/.local/state/a5tream/NAME.PID`. The PID in the file's name is that of the script that runs the link.

The file goes away when the program ends. After a crash it can stay behind, and then nothing answers at that port.

A link started without a name has a control port only if you ask for one:

```
a5tream hear --ctl 47310 --card
```

`--ctl 1` takes any free port and prints it. `--ctl-file FILE` writes it to a file in the form above, and does not remove the file afterwards.

### An example in Python

```python
import glob
import os
import socket


def ask(name, command):
    """Send one command to the a5tream that runs under a name, and return the lines of its reply."""
    notes = glob.glob(os.path.expanduser(f"~/.local/state/a5tream/{name}.[0-9]*"))
    port = int(open(notes[0]).read().split()[0])
    lines = []

    with socket.create_connection(("127.0.0.1", port)) as link:
        link.sendall((command + "\n").encode())
        for line in link.makefile():
            line = line.rstrip("\n")
            if line == "OK":
                return lines
            if line.startswith("ERR"):
                raise ValueError(line)
            lines.append(line)

    raise ConnectionError("the link ended")


for line in ask("headset", "STATUS"):
    print(line)
```

### In the code

`src/ctlsrv.*` is the program's side, for both. `src/ctlclient.*` is the other side, as used by `a5control`, `a5hell` and `a5web`.
