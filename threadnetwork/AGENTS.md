# Agent Context: Thread Network HAL (`android.hardware.threadnetwork`)

This document serves as a guide for AI agents and developers working on the Android Thread Network HAL.

## Overview
The Thread Network HAL provides the interface between the Android system (specifically the Thread network service) and the physical or simulated Thread radio chip (Radio Co-processor or RCP). It communicates using the **Spinel** protocol.

## Architecture

### Single-Threaded Mainloop
A critical design feature of this HAL is its **single-threaded architecture**.
*   The entire service runs in a single thread driven by the OpenThread POSIX mainloop manager (`ot::Posix::Mainloop::Manager`).
*   **Binder Polling**: Instead of using a binder thread pool, the service sets up binder to use polling (`ABinderProcess_setupPolling`). The binder file descriptor (`mBinderFd`) is registered with the OpenThread mainloop (`select()` loop).
*   **Execution Flow**: The mainloop (`Service::startLoop` in `service.cpp`) calls `select()`. When either a binder transaction or a radio event occurs, it is handled sequentially in the same thread.
*   **Implication**: There are **no concurrency concerns** between binder calls (like `sendSpinelFrame`) and internal HAL processing. Do NOT introduce multi-threading or locks unless absolutely necessary and carefully integrated with the `select` loop.

### Radio Interfaces
The HAL abstracts the communication link to the radio chip using OpenThread's `SpinelInterface`. The interface type is determined at runtime via a **Radio URL** passed to the service.

#### Supported Radio URL Schemes:

1.  **UART**:
    *   **Scheme**: `spinel+hdlc+uart://`
    *   **Example**: `spinel+hdlc+uart:///dev/ttyACM0?uart-baudrate=460800`
    *   **Implementation**: Uses `ot::Posix::HdlcInterface` (from OpenThread library).
2.  **SPI**:
    *   **Scheme**: `spinel+spi://`
    *   **Example**: `spinel+spi:///dev/spidev0.0?gpio-int-device=/dev/gpiochip0&gpio-int-line=154&gpio-reset-device=/dev/gpiochip0&gpio-reset-line=25&spi-mode=0&spi-speed=1000000`
    *   **Implementation**: Uses `ot::Posix::SpiInterface` (from OpenThread library).
3.  **Socket**:
    *   **Scheme**: `spinel+socket://`
    *   **Example**: `spinel+socket:///user/data/thread_hal.sock`
    *   **Implementation**: Uses `SocketInterface` (local implementation in `aidl/default/socket_interface.cpp`). Primarily used by 3rd-party programs forwarding Spinel frames.
4.  **Simulation (Forkpty)**:
    *   **Scheme**: `spinel+hdlc+forkpty://`
    *   **Example**: `spinel+hdlc+forkpty://user/bin/ot-rcp?forkpty-arg=1`
    *   **Usage**: Used automatically in simulation environments (e.g., emulator) when no command-line arguments are passed. It forks the `ot-rcp` binary.

## Key Entry Points

*   [IThreadChip.aidl](aidl/android/hardware/threadnetwork/IThreadChip.aidl): Defines the binder IPC interface.
*   [main.cpp](aidl/default/main.cpp): Service entry point. Parses command-line arguments (Radio URLs) to register `ThreadChip` instances. Handles simulation fallback.
*   [service.cpp](aidl/default/service.cpp): Implements the main `select` loop that drives both Binder and OpenThread events.
*   [thread_chip.cpp](aidl/default/thread_chip.cpp): Implements `IThreadChip`. Bridges binder calls to the underlying `SpinelInterface` and registers itself as a mainloop source.
*   [socket_interface.cpp](aidl/default/socket_interface.cpp): Implements socket-based communication for 3P forwarders.

## Operational Rules for Agents

*   **Preserve Single-Threaded Design**: Do not spawn background threads for handling radio I/O or binder calls. Everything must hook into the `ot::Posix::Mainloop` using the `Source` interface.
*   **Hardware Reset Recommendation**: It is strongly recommended that production hardware supports a physical hardware reset pin.
    *   If unsupported, `IThreadChip.hardwareReset()` returns `EX_UNSUPPORTED_OPERATION`.
    *   If using `SocketInterface`, a hardware reset call sends a special Spinel command to the 3P forwarder, which is expected to perform the physical reset.
*   **Dependencies**: The HAL implementation only relies on the `SpiInterface` and `HdlcInterface` from the OpenThread POSIX platform libraries (`openthread-posix` etc. linked statically).
*   **APEX Packaging**: The HAL is packaged as an APEX (`com.android.hardware.threadnetwork`). There is a simulation override APEX (`com.android.hardware.threadnetwork-simulation-rcp`) for emulator builds.
