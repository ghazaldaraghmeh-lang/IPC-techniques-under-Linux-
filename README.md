# Civil Status Department Simulation (IPC under Linux)

## Project Overview

The **Civil Status Department Simulation** is a Linux-based application developed in C to simulate the process of registering newborn babies in a civil status department.

The system uses multiple independent processes to represent registration counters, where each counter operates concurrently and handles family registration requests. The project demonstrates parallel programming concepts, process management, and Inter-Process Communication (IPC).

An OpenGL-based graphical interface is used to visualize the simulation and monitor the activity of registration counters.

## Main Features

- **Family Arrival Simulation:** Families arrive at random time intervals.
- **Ticket Management:** Each family receives a unique ticket number upon arrival.
- **Multiple Registration Counters:** Several independent counters serve families concurrently.
- **Process Management:** Each registration counter runs as a separate process.
- **Birth Registration:** The system registers newborn information, including names, gender, birth date, birth time, parents' IDs, and hospital.
- **Multiple Babies per Family:** A family can register one or more newborn babies, including twins, triplets, and quadruplets.
- **Employee Rest Periods:** Each counter employee takes a random rest period between serving families.
- **Registration Records:** Successfully registered babies are saved to an output file.
- **Simulation Monitoring:** The graphical interface displays counter states and simulation statistics.
- **Configurable Parameters:** Simulation settings can be modified through a configuration file.

## Technologies Used

- **Programming Language:** C
- **Operating System:** Linux
- **Parallel Programming:** Multiprocessing
- **Process Management:** `fork()`, `waitpid()`
- **Inter-Process Communication (IPC):**
  - Message Queues
  - Shared Memory
  - Semaphores
- **Synchronization:** Semaphore-based mutual exclusion
- **Graphical Interface:** OpenGL / FreeGLUT
- **Build System:** Makefile

## Inter-Process Communication

The project uses three main IPC mechanisms:

| IPC Mechanism | Purpose |
|---|---|
| Message Queues | Transfer family registration requests between processes. |
| Shared Memory | Share simulation data and statistics between processes. |
| Semaphores | Synchronize access to shared resources and prevent concurrent access conflicts. |

## Simulation Workflow

1. The main process initializes the simulation and IPC resources.
2. The parent generator creates families at random intervals.
3. Each family receives a unique ticket number and is added to the waiting queue.
4. Available registration counters receive family requests.
5. Each counter validates the family's information.
6. The counter registers newborn babies individually.
7. Registration details are saved to the output file.
8. After completing a family, the employee takes a random rest period.
9. The simulation continues until one of the configured stopping conditions is reached.
10. The system terminates its processes and releases IPC resources.

## Configuration

The simulation parameters are controlled through `config.txt`.

Example configuration:

```ini
NUM_COUNTERS=3

ARRIVAL_INTERVAL_MIN_SEC=1
ARRIVAL_INTERVAL_MAX_SEC=3

BABIES_PER_FAMILY_MIN=1
BABIES_PER_FAMILY_MAX=4

MAX_WAIT_BEFORE_SERVICE_SEC=20

EMPLOYEE_REST_MIN_SEC=1
EMPLOYEE_REST_MAX_SEC=3

MAX_RUNTIME_SEC=120
REGISTERED_BABIES_THRESHOLD=60
UNHAPPY_FAMILIES_THRESHOLD=10
COUNTER_REGISTERED_BABIES_THRESHOLD=25

PROCESSING_PER_BABY_MIN_SEC=2
PROCESSING_PER_BABY_MAX_SEC=4
```

These values can be adjusted to test different simulation scenarios.

## Requirements

To build and run the project, you need:

- Linux environment or WSL.
- GCC compiler.
- Make.
- OpenGL development libraries.
- FreeGLUT.

On Ubuntu or WSL, install the required packages using:

```bash
sudo apt update
sudo apt install -y build-essential freeglut3-dev libgl1-mesa-dev
```

## Build and Run

Open a terminal in the project source directory and execute the following commands:

**1. Clean previous build files (optional):**

```bash
make clean
```

**2. Compile the project:**

```bash
make
```

**3. Run the simulation:**

```bash
./civil_status config.txt
```

**4. Clean generated build files when finished (optional):**

```bash
make clean
```

## Output

The system generates registration records for successfully registered newborn babies.

Each record contains the relevant birth and family information, along with a unique registration number.

## Learning Objectives

This project demonstrates practical applications of:

- Linux process creation and management.
- Concurrent execution using multiple processes.
- Inter-Process Communication mechanisms.
- Process synchronization and mutual exclusion.
- Shared resource management.
- Parallel programming concepts.
- Building and monitoring a real-time simulation.

## Authors

**Project Team:**
- Ghazal Salah
- Maisam Alawi
- Waab Abu Rukab
- Sadeel Hamouda

---

**Civil Status Department Simulation – Parallel Birth Registration Using C and Linux IPC.**
