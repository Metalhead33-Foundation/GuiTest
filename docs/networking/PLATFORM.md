# Platform I/O {#doc_platform}

*Readiness and completion, the wakeup seam, and the streaming ring buffers*

This note records the OS-facing sidequest that sits beside the netcode milestones:
portable readiness pollers, completion wrappers, and the contiguous ring buffer
extracted from Haruka.

## Readiness vs. completion

Two different kernel models are intentionally kept separate:

| Model | Linux | Windows | Elvavena seam | Euphemy wrapper |
|---|---|---|---|---|
| Readiness: "which handle is ready?" | epoll / kqueue / `select` | WSAPoll | `Elv::Io::EventPoller` | `EpollPoller`, `KqueuePoller`, `WSAPollPoller`, `SelectPoller`, `createEventPoller()` |
| Completion: "this operation finished, here is its result" | io_uring | IOCP | `Elv::Io::AsyncCompletion` | `IoUring`, `Iocp` |
| Control-thread wakeup | eventfd / pipe | loopback UDP pair | `Elv::Io::EventLoopWakeup` | `WakeupEvent`, `createWakeupEvent()` |

A completion API cannot be forced into a readiness interface without losing the
operation result, the submitted buffer ownership and the completion ordering. The
two seams therefore coexist.

### Readiness

`EventPoller` uses opaque `intptr_t` handles (file descriptor or SOCKET), an
`EventMask` (`Read`/`Write`/`Error`/`Hangup`), optional `PollFlags`
(edge-triggered/one-shot) and caller tokens. `wait()` takes an optional timeout;
an empty optional means infinite and zero means a non-blocking poll.

`EpollPoller` supports level/edge/one-shot registrations and maps epoll flags back
to the abstract mask. `KqueuePoller` maps the read/write filters to the same mask
and uses `EV_CLEAR`/`EV_ONESHOT`. `WSAPollPoller` supports sockets only; file and
pipe HANDLEs need IOCP. `SelectPoller` is the portable `select(2)` floor: it enforces
the `FD_SETSIZE` handle range and level-triggered semantics, and is the fallback when
the preferred backend cannot be created. `createEventPoller(Auto)` selects epoll on
Linux, kqueue on Apple/BSD and WSAPoll on Windows, then falls back to `select`
(`Auto` always yields a poller); an explicit backend request is answered literally and
returns `nullptr` when unavailable.

A signal that interrupts the wait is reported as *zero events*, not as an error, on
every backend (`EINTR` on POSIX, `WSAEINTR` on Windows). A loop that also services
signals otherwise sees readiness failures that are not failures; the caller simply
waits again.

### Event loop variants

`Elv::Util::EventLoop` remains the pure command pump. `Elv::Util::PollingEventLoop`
is the second variant: it owns an `EventPoller` and an `EventLoopWakeup`, executes
commands sequentially, blocks in the poller, and dispatches ready handles to
function-pointer handlers. `add`/`modify`/`remove` from another thread marshal
through the command queue, keeping all poller access on the loop thread.
`createPollingEventLoop()` in Euphemy wires the native poller and wakeup together.

The wakeup is eventfd on Linux, a non-blocking pipe on other POSIX systems, and a
loopback UDP socket pair on Windows (WSAPoll cannot watch a Win32 event handle).

### Timers and cancellation

`PollingEventLoop::addTimer(handle, delay, handler, interval)` schedules work on the
loop thread. A timer is associated with the handle it was registered for (or
`InvalidNativeHandle` for a pure timer); `cancelTimer(id)` removes one and
`cancelTimers(handle)`/`remove(handle)` remove the handle's pending timers. An interval
turns the timer into a repeating one. The loop runs due timers after each command batch
and computes the next poll timeout from the earliest deadline, so a pending timer never
needs a busy poll.

`cancellationToken()` returns a `std::stop_token` that `cancel()` and `stop()` cancel. A
registered `std::stop_callback` notifies the wakeup handle, which means `cancel()`
interrupts an in-flight `wait()` even when it was waiting with an infinite timeout. A
handler can hold the token to tell "the loop is stopping" apart from ordinary shutdown of
its own work.

### Completion

`IoUring` wraps liburing with RAII queue ownership and helpers for NOP, read,
write, accept (single, multishot and into a fixed-file table), connect, open,
socket and close into that table, installing slots back out as descriptors,
`statx`, `files_update`, poll-add, timeout, registered-buffer and fixed-file I/O,
`sendmsg`/`recvmsg`, provided-buffer rings (buffer-select, multishot, bundle and
incremental), zero-copy sends, `linkLastQueued` chains, `submitCancel`,
`submitMsgRing`/`submitMsgRingFile` for handing work or descriptors to another
ring, futex wait/wake/waitv, `waitid`, an event descriptor for sharing a readiness
loop, and a submission-queue polling thread (`IoUringOptions`).
`wait()` submits pending SQEs and fills a span of `Elv::Io::AsyncCompletion`
records. `Iocp` wraps `CreateIoCompletionPort`/`GetQueuedCompletionStatus` with
the same result record shape (`IocpCompletion` carries the overlapped pointer and
Win32 error). Windows accept/connect/send/receive are submitted as the caller's
overlapped operations on an associated socket, then delivered through `Iocp::wait`.

The completion record carries the five fields those operations need beyond a
result: `bufferId` (which provided buffer was filled), `more` (the request is
still armed), `notification` (a zero-copy release, not a transfer),
`socketNotEmpty` (read again at once) and `bufferMore` (this buffer is still the
kernel's).

`liburing` is optional at compile time. `Euphemy.pro` links it only when
`pkg-config --exists liburing` succeeds and defines `MH_HAS_IO_URING`; otherwise
`EuphIoUring.cpp` compiles runtime-unavailable stubs. Even with liburing linked,
Android, ChromeOS, Docker seccomp profiles and some server kernels can reject
`io_uring_setup`. `IoUring::isValid()` and `IoUring::runtimeAvailable()` expose that,
and `createIoUringIfAvailable()` gives callers a one-call null fallback. Callers
should fall back to epoll/WSAPoll for readiness or
`Elv::Io::Async<Elv::Util::ThreadPool>` for blocking file work.

## Futex

No futex wrapper is needed. C++20 `std::atomic::wait`, `notify_one` and
`notify_all` cover the portable wait/notify primitive that used to require a
platform futex layer.

## Ring buffers: two contracts

`Elv::Util::RingBuffer<T>` stores `std::optional<T>` slots. It is a logical-order
history container: move-only and non-default-constructible elements are supported,
and network code uses it for clock samples, checksums and prediction history.

`Elv::Util::ContiguousRingBuffer<T>` stores one preallocated `std::vector<T>` and
exposes contiguous `readSpan()`/`writeSpan()` regions. It is the streaming
container extracted from `Hrk::RingBufferedStreamer`: decoders fill a contiguous
free span, consumers drain a contiguous filled span, and a wrapped buffer is
handled with at most two copies.

They are intentionally not unified. The slot buffer's flexibility (arbitrary
element lifetimes) conflicts with the contiguous buffer's bulk-span contract. The
Haruka streamer now uses `ContiguousRingBuffer<float>` and keeps only its decoder
and state-cursor logic.

## Not yet done

- WSAPoll, IOCP and kqueue are compiled but not exercised by Linux CI, and
  `.github/workflows/platform-ci.yml` has never run on a Windows or BSD host. The io_uring
  tests skip cleanly when `io_uring_setup` is disabled or the kernel refuses provided-buffer
  rings, and the SQPOLL case skips where the kernel does not permit it.
- io_uring is a wrapper, not a liburing binding: it covers the operations this tree
  needs, in this tree's terms (`FutexDomain`, `AsyncCompletion`), and an opcode that
  a future consumer wants is added there rather than exposed as raw liburing.
- The polling loop's timers are one-shot or fixed-interval; a cron-like calendar or a
  drift-corrected periodic schedule is a caller policy, not a loop primitive.

## Tests

```sh
cd build/Desktop-Debug
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/Kaldi ./UnitTests/UnitTests "[ringbuffer]"
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/Kaldi ./UnitTests/UnitTests "[eventloop]"
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/Kaldi ./UnitTests/UnitTests "[timer]"
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/Kaldi ./UnitTests/UnitTests "[epoll]"
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/Kaldi ./UnitTests/UnitTests "[kqueue]"
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/Kaldi ./UnitTests/UnitTests "[uring]"
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/Kaldi ./UnitTests/UnitTests "[iocp]"
```

## References

- [`index.md`](index.md) — the documentation tree this note is a child of.
- [`Lib/Elvavena/Io/ElvEventPoller.hpp`](../../Lib/Elvavena/Io/ElvEventPoller.hpp),
  [`Lib/Elvavena/Io/ElvEventLoopWakeup.hpp`](../../Lib/Elvavena/Io/ElvEventLoopWakeup.hpp) and
  [`Lib/Elvavena/Io/ElvAsyncCompletion.hpp`](../../Lib/Elvavena/Io/ElvAsyncCompletion.hpp) — the
  three portable seams.
- [`Lib/Elvavena/Util/Concurrency/ElvPollingEventLoop.hpp`](../../Lib/Elvavena/Util/Concurrency/ElvPollingEventLoop.hpp)
  — the command/timer loop and its cancellation token.
- [`Lib/Euphemy/Platform/EuphEventPollerFactory.hpp`](../../Lib/Euphemy/Platform/EuphEventPollerFactory.hpp)
  — the factory that selects the concrete poller and wakeup.
- [`Lib/Elvavena/Util/Containers/ElvRingBuffer.hpp`](../../Lib/Elvavena/Util/Containers/ElvRingBuffer.hpp) and
  [`Lib/Elvavena/Util/Containers/ElvContiguousRingBuffer.hpp`](../../Lib/Elvavena/Util/Containers/ElvContiguousRingBuffer.hpp)
  — the two buffer contracts compared in this note.
- [`UnitTests/tests/platform/PlatformWrappersTests.cpp`](../../UnitTests/tests/platform/PlatformWrappersTests.cpp)
  — the pollers, pollers-vs-completion split and ring buffers as executable spec.
- \ref mod_elvavena and \ref mod_euphemy — the module pages for the two halves.

