# Kernel Profiler

Kernel Profiler records what a Windows PC was doing while a game ran, and works out why some of its frames came late. It reads ETW, the event log built into Windows, so there is no driver to install and nothing is put inside the game.

![Overview and Stutters side by side: a chart of frame times with each slow frame marked in the color of its cause, and the list of causes with the time each one cost](docs/images/overview.png)

*Overview and Stutters on a capture of a small test game that stutters on purpose, for known reasons.*

## What it tells you

- Which frames were late, by how much, and what each one was waiting for: the game's own code, another thread, a lock, the disk, the graphics card, a driver or another program.
- What keeps the frame rate from going higher: CPU, graphics card, FPS limiter or VSync.
- FPS, lows, input latency, and whether the motion on the screen was even.
- What the rest of the PC was doing at that moment, on the same time axis: CPUs and their real speed, graphics card, memory, disks, network, drivers and sound.
- Which functions take the time, down to the instruction and source line, and what changed between two captures.

When it cannot explain something, it says so.

## Requirements

- Windows 10 or 11, 64-bit.
- Administrator permission to record. Opening a capture does not need it.
- To build: Visual Studio with the C++ tools, CMake 3.25 or newer and Ninja. The first build downloads Dear ImGui.

## Build

```powershell
.\build.ps1
.\build\Release\kprof-gui.exe
```

The window starts `kprof.exe` to record, so keep both programs in the same folder.

## Finding a stutter

![Start page with the two ways of recording](docs/images/start.png)

1. If the stutter is easy to repeat, choose **Record everything** on the start page. If it only happens now and then, choose **Catch the next stutter**: it keeps the last seconds in memory and saves them when a frame takes too long.
2. Start, accept the permission that Windows asks for, and play. If you feel something odd, press Ctrl+Shift+F11 to mark the moment.
3. Press Ctrl+Shift+F10 to stop. A full recording also stops by itself after 5 minutes or when the game closes.
4. Overview opens with what cost the most time. Stutters lists the slow frames; click one and every view shows that moment.

After a session of catching stutters, **See the summary** covers all the slow frames you had, whether or not a file caught them.

## The views

Overview, Timeline and Stutters are open from the start. The others are in the **Advanced** menu. They all share the selection: choose a frame, a stretch of time or a program in one, and the rest follow.

Each kind of cause keeps its color everywhere: blue for CPU work, amber for no free CPU, red for a driver, magenta for the disk, teal for the graphics card, lavender for a timer or the screen, and light gray for what could not be explained.

### Overview

Where to start, and often enough on its own. It is the image at the top of this page. The title says what cost the most time. Below it are the FPS, the lows and the latency, a chart with every frame of the capture, and the causes in order of the time they took. **Show me** takes you to where each one happened. When the game itself worked for longer, it also names the function that grew compared with normal frames, or the file it is in if its functions have no names.

It also says when several slow frames came close together, when the frame rate stayed low for half a second or more even if no single frame stands out, and when you had another program in front of the game. Many games slow down on purpose then, so those frames are set apart: they are not in the figures or among the slow ones. If the game was behind for most of the capture, they are judged like the others.

Further down are the programs that used the CPU and the settings of the PC that can matter, such as the power plan.

### Stutters

For finding out why one particular frame was late.

![Stutters: on the left the causes and the list of slow frames, on the right one frame that took 51.8 ms instead of 10.3 ms](docs/images/stutters.png)

On the left, all the causes and all the slow frames. On the right, the chosen frame next to a normal one, and the chain that leads to what held it up. Here a frame took 51.8 ms instead of 10.3 ms. The `render` thread was waiting for `lock-holder`, and that one was reading a file from the disk for 40.8 ms. The functions where each thread stopped are there too, which is what a developer needs to fix it.

### Timeline

For seeing everything that happened at one moment.

![Timeline around a slow frame: the frame on top, what each CPU was running, and the threads of the game with the path of the frame drawn over them](docs/images/timeline.png)

Time goes from left to right. From top to bottom: the frames, the graphics card, memory, disk, network, sound, each CPU with the program it was running, and the threads of the game. Groups without data do not appear. In the image, the line that goes from `render` down to `lock-holder` is the path of the slow frame, and the parts in red are what held it up: its reads from the disk.

The wheel zooms, dragging moves, and dragging with the right button selects a stretch of time. F8 jumps to the next slow frame and Shift+F8 to the previous one, from any view.

### Frames

For knowing how well the game runs in general, and what to change to make it run faster.

![Frames: figures on top, the time of each frame, what limits the frame rate, CPU and graphics card time, and latency](docs/images/frames.png)

**What limits it** says whether the CPU, the graphics card, an FPS limiter or VSync is holding the frame rate back. In the image it is a limiter, so with a faster graphics card the FPS would stay the same. The charts show the time of each frame, how long the CPU and the graphics card were busy with it, and the latency.

**Motion error** is how unevenly the frames reached the screen compared with when the game made them. When it is high, movement looks jerky even if the FPS are steady.

### Threads

For knowing which threads get a CPU when there are not enough for all of them, and whether a priority that you set is really there.

![Threads: the threads of the test game with their CPU time, their base and real priority, the CPUs they may use and the time they were ready without one](docs/images/threads.png)

*Base priority* is the one that the program, or somebody else, chose. *Real priority* is the one that the thread ran at, which can be higher because Windows raises it for a while. In the image, somebody changed the one of `render` from 10 to 15 during the recording. *CPU taken* counts the times that another thread took its place, and the column after it, which the image leaves out, says which one did it most.

A thread without a name shows the file that it started in, such as `nvwgf2umx.dll`, which is part of the graphics driver.

### Functions, Call tree and Flame graph

For developers, or for finding out which part of a program is using the CPU.

![Flame graph of the test game, with the code of the game in blue, Windows in green, drivers in red and the kernel in beige](docs/images/flamegraph.png)

The three show the same data. **Functions** is a list, with the most expensive on top. **Call tree** shows who calls each one. **Flame graph** draws that tree: the wider a block, the more time it took, and what it calls is underneath.

![Functions: the list of functions with the time of each one](docs/images/functions.png)

*Self* is the time in the function itself, and *Total* adds what it calls. Call tree and Flame graph can also show the time spent waiting instead of running. **Compare with…** in the flame graph colors what costs more than in another capture in red and what costs less in green, and leaves in gray what may be chance.

### Code

For going from a slow function to the exact place.

![Code: the source of a function on the left and its instructions on the right, with the share of time of each one](docs/images/code.png)

The source on the left, if it is on this PC, and the instructions on the right, with the share of time of each. The time usually shows one instruction after the slow one, so look just above the highest figure too.

### Files

For stutters caused by the disk, or by something that checks files as they are opened, such as an antivirus.

![Files: each file with what was read and written, the time the disk was busy with it and its slowest call](docs/images/files.png)

What was read and written in each file, how long the disk was busy with it, and the slowest single operation. *Calls* counts what the program asked for, including what never reached the disk.

### Memory

For games that run out of memory, or that use more and more.

![Memory: the totals of the PC and the row of the test game](docs/images/memory.png)

On top, the whole PC: the most memory in use, the least that was free, and the video memory. Below, each program, how much it grew and how much of its video memory did not fit in the graphics card. The image shows only the row of the test game.

### Network

For telling a stutter from a connection problem.

![Network: data received and sent over time, with a pause of 318 ms marked](docs/images/network.png)

What each program sent and received. If a game was getting packets at a steady pace and they stopped, the pause is marked. Here nothing arrived for 318 ms, when a packet used to come every 16.5 ms.

### DPC and ISR

For suspecting a driver, for example when the sound crackles or the whole PC stops for an instant.

![DPC and ISR: the routines of drivers and Windows with the time each one took](docs/images/interrupts.png)

Drivers can stop whatever a CPU is doing to attend to a device. This lists each of those routines, the driver it belongs to, how often it ran and its longest time. *On frames* is how much it took from the frames of the game.

### Events

For checking what else happened when you noticed something.

![Events: the priorities that the game set in its own threads, a program of Windows that closed, and the priority of the render thread changed from outside](docs/images/events.png)

The moments that you marked with Ctrl+Shift+F11, the programs that opened or closed, when the game stopped being in front, and the priorities that were set in the threads of the game, with the slow frame around then, if there was one. It also lists the threads that joined MMCSS, which gives priority to sound and games, but not those that had joined before the recording. That two things happened at once does not prove that one caused the other.

### Hardware

For developers who want to know why a piece of code is slow.

![Hardware: instructions, instructions per cycle, clock speed, cache misses and branch misses of each thread](docs/images/hardware.png)

It tells whether a slow frame did more work or the same work more slowly, for example because it was waiting for memory. It is only filled in if **Hardware counters** was turned on in the options before recording, and not every PC has them.

## Sharing the results

![Image made with Share as an image: FPS, the chart of frames and the three main causes](docs/images/share.png)

The **File** menu has five ways to take the results out:

- **Share as an image…** makes the picture above, to paste in a chat.
- **Export report…** saves one page with the results, which opens in any browser.
- **Export data…** saves JSON, or a CSV of the frames that CapFrameX can open.
- **Save a copy with names…** saves the whole capture, ready to open on another PC.
- **Send to the developer…** saves a small file about one slow frame. It does not send anything by itself.

## From the console

```powershell
kprof run -d 10                      # record 10 seconds and print a CPU report
kprof watch --auto 25                # save the last seconds when a frame takes over 25 ms
kprof summary kprof.etl              # what cost the game time
kprof frames kprof.etl -p game.exe   # FPS, latency, limits and each slow frame
kprof html kprof.etl                 # a page of results to share
```

A new recording never replaces an earlier one: if there is already a `kprof.etl`, it is called `kprof-001.etl`. With `-o` you choose the name.

`kprof.exe` is in `build\Release` too. Run it with `help` to see the rest of the commands, for files, network, memory, comparisons and exports. Captures are normal `.etl` files and also open in Windows Performance Analyzer.

## Before you share a capture

Nothing you record is uploaded. The only thing the program downloads is the symbols of Windows, from Microsoft, and you can turn that off.

A capture file does hold private things: the path and command line of every program that was open, which can include your user name and sometimes a password, by default the paths of the files that were open, and the names of the Windows services that were running. Send **File > Export report…** or **File > Share as an image…** instead. Both leave out your name, the name of the PC, folders and command lines. To report a problem to the developer of a game, **File > Send to the developer…** saves a small file about one slow frame with most of that removed. It still has the names of all the programs that were open and of some of the files in use, so send it privately, only to somebody you trust.

Network contents and addresses are never in a capture, and neither is anything you type. There is one exception outside the capture: if `kprof` is killed while it records, Windows can keep the last of those events, with addresses or keys in them, in `System32\LogFiles\WMI\RtBackup` until the next recording or a restart.

## Limits

- Counter-Strike 2 is the only real game it has been tested with. The rest were programs that draw with Direct3D and Vulkan. All of it was on an NVIDIA card.
- AMD and Intel graphics, OpenGL, hybrid CPUs and Windows 10 are supported by design, but have not been tested on real hardware.
- Recording can lower the frame rate. In a match of Counter-Strike 2 with bots, on a Ryzen 5 3600, **Everything** took almost a fifth of it, and turning off **Waits** did not help. **Less detail** hardly took any, but it often leaves the causes unexplained. In a still scene of the same game none of them was noticeable. If recording took 3% or more of the CPU time of the game, the capture says so.
- Without the symbols of Windows, some causes cannot be told apart.

## Contributing

GitHub builds every change, with warnings as errors. The unit tests are not in the repository, so say in the pull request how you checked yours.

Do not attach captures to an issue, and not the file from **Send to the developer…** either, because of what they contain. Issues are public. A report from **File > Export report…** is enough to start with.

The third-party code it uses is listed in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
