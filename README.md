# ENCS4330 Project 2 - Civil Status Department (IPC under Linux)

## Build and run
    make            # builds civil_status, counter, families, gui
    ./civil_status config.txt            # with OpenGL window (needs freeglut)
    ./civil_status --headless config.txt # no GUI (testing)
    ./civil_status --debug config.txt    # prints IPC ids, child PIDs, reaping

Keep the four executables in the same folder: civil_status finds them next to itself.

## Processes (fork + exec)
civil_status forks, and each child exec()s its own program, so `ps` shows a different name per process:

| Process | Role |
|---|---|
| civil_status | Supervisor: creates the IPC objects, forks/execs the children, checks stop conditions, reaps children, removes the IPC objects, writes the report footer |
| counter1..N | One registration counter each: receives a family, validates it, assigns a unique registration number, appends to newly_born.txt, then rests |
| families | Generates arriving families at random intervals, gives each a serial number (ticket); families waiting longer than MAX_WAIT leave unhappy |
| gui | OpenGL view of the queue, counters and statistics |

Check with: `ps -ef --forest | grep -E "civil_status|counter|families|gui"`

## IPC choices
- Message queue: families -> counters. The queue hands each waiting family to exactly one free counter (blocking msgrcv, no busy waiting).
- Shared memory: families table, counter states, statistics, event log. No pointers inside it, so every process can attach it at any address.
- Semaphore (one, with SEM_UNDO): mutual exclusion on the shared memory and on the registration number / output file append, so numbers are unique and records never interleave.
- Signals: SIGINT/SIGTERM trigger a clean stop and cleanup.

## Stop conditions (all in config.txt)
max runtime, total registered babies, unhappy families, babies registered by a single counter.

## Config
All values (counters, rates, babies per family, waits, rests, thresholds, file names, seed) are read from the file given on the command line.
