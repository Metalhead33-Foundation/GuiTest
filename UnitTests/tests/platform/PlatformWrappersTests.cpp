/**
 * @file PlatformWrappersTests.cpp
 * @brief Tests for the contiguous streaming buffer and OS wrapper seams.
 *
 * The event tests use a pipe on Linux so they exercise the real epoll backend.
 * The io_uring case skips cleanly when the kernel or sandbox disables it, which
 * is the same runtime fallback the production factory expects.
 */
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Util/Containers/ElvContiguousRingBuffer.hpp>
#include <Elvavena/Util/Concurrency/ElvPollingEventLoop.hpp>
#include <Euphemy/Platform/EuphEventPollerFactory.hpp>
#include <Euphemy/Platform/EuphIocp.hpp>
#include <Euphemy/Platform/EuphIoUring.hpp>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <future>
#include <span>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

#if defined(__linux__)
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

using namespace std::chrono_literals;
using Elv::Io::EventMask;
using Elv::Io::PollEvent;
using Elv::Util::ContiguousRingBuffer;

#if defined(__linux__)
struct EventLatch {
	std::promise<std::uint64_t> token;
	int descriptor = -1;
};

void onReadable(void* userData, const PollEvent& event) {
	auto* latch = static_cast<EventLatch*>(userData);
	char byte = 0;
	read(latch->descriptor, &byte, 1);
	try {
		latch->token.set_value(event.token);
	} catch (...) {
		// A later level-triggered notification may race the first delivery.
	}
}
#endif

} // namespace

TEST_CASE("Contiguous ring buffer exposes wrapped spans and bulk copies", "[platform][ringbuffer]")
{
	ContiguousRingBuffer<int> buffer(5);
	CHECK(buffer.capacity() == 5);
	CHECK(buffer.free() == 5);
	CHECK(buffer.writeSpan().size() == 5);

	const int first[] { 1, 2, 3, 4, 5 };
	CHECK(buffer.write(first, 5) == 5);
	CHECK(buffer.full());
	CHECK(buffer.readSpan().size() == 5);

	int output[5] {};
	CHECK(buffer.read(output, 3) == 3);
	CHECK(output[0] == 1);
	CHECK(output[2] == 3);
	CHECK(buffer.size() == 2);

	const int second[] { 6, 7, 8 };
	CHECK(buffer.write(second, 3) == 3); // wraps: [4,5,6,7,8]
	CHECK(buffer.size() == 5);
	CHECK(buffer[0] == 4);
	CHECK(buffer[4] == 8);

	CHECK(buffer.read(output, 5) == 5);
	CHECK(output[0] == 4);
	CHECK(output[2] == 6);
	CHECK(output[4] == 8);
	CHECK(buffer.empty());
}

TEST_CASE("Contiguous ring buffer supports push/pop and resize", "[platform][ringbuffer]")
{
	ContiguousRingBuffer<int> buffer(2);
	CHECK(buffer.push(1));
	CHECK(buffer.push(2));
	CHECK_FALSE(buffer.push(3));
	int value = 0;
	CHECK(buffer.pop(value));
	CHECK(value == 1);
	CHECK(buffer.push(3));
	CHECK(buffer[0] == 2);
	CHECK(buffer[1] == 3);

	buffer.resize(4);
	CHECK(buffer.capacity() == 4);
	CHECK(buffer.empty());
	CHECK(buffer.writeSpan().size() == 4);

	ContiguousRingBuffer<int> empty(0);
	CHECK_FALSE(empty.push(1));
	CHECK(empty.writeSpan().empty());
	CHECK(empty.readSpan().empty());
}

TEST_CASE("Event poller factory selects a usable backend", "[platform][poller]")
{
	auto poller = Euph::Platform::createEventPoller();
	REQUIRE(poller != nullptr);
	CHECK(poller->isValid());
	CHECK(poller->backendName() != nullptr);
	CHECK(std::string(poller->backendName()).size() > 0);
	CHECK(std::string(Euph::Platform::defaultEventPollerName()).size() > 0);
}

#if defined(__linux__)
TEST_CASE("Epoll poller reports pipe readiness and honours modify/remove", "[platform][epoll]")
{
	auto poller = Euph::Platform::createEventPoller(Euph::Platform::PollerBackend::Epoll);
	REQUIRE(poller != nullptr);
	REQUIRE(poller->isValid());

	int descriptors[2] { -1, -1 };
	REQUIRE(pipe(descriptors) == 0);
	const auto readHandle = static_cast<Elv::Io::NativeHandle>(descriptors[0]);
	REQUIRE(poller->add(readHandle, EventMask::Read, 11));

	std::array<PollEvent, 4> events {};
	CHECK(poller->wait(events, 0ms) == 0);

	const std::byte byte { 0x5A };
	REQUIRE(write(descriptors[1], &byte, 1) == 1);
	int ready = poller->wait(events, 100ms);
	REQUIRE(ready >= 1);
	CHECK(events[0].handle == readHandle);
	CHECK(events[0].token == 11);
	CHECK(Elv::Io::hasEvent(events[0].events, EventMask::Read));

	REQUIRE(poller->modify(readHandle, EventMask::Read, 22));
	CHECK(poller->wait(events, 0ms) >= 1);
	CHECK(events[0].token == 22);

	REQUIRE(poller->remove(readHandle));
	CHECK_FALSE(poller->remove(readHandle));

	close(descriptors[0]);
	close(descriptors[1]);
}
#endif

TEST_CASE("Polling event loop executes commands and dispatches readiness", "[platform][eventloop]")
{
	auto loop = Euph::Platform::createPollingEventLoop();
	REQUIRE(loop != nullptr);
	CHECK(loop->isValid());
	CHECK(loop->running());
	CHECK(loop->enqueueSync([] { return 42; }) == 42);
	auto asyncResult = loop->enqueueAsync([] { return 7; });
	CHECK(asyncResult.get() == 7);

#if defined(__linux__)
	int descriptors[2] { -1, -1 };
	REQUIRE(pipe(descriptors) == 0);
	EventLatch latch;
	latch.descriptor = descriptors[0];
	const auto readHandle = static_cast<Elv::Io::NativeHandle>(descriptors[0]);
	REQUIRE(loop->add(readHandle, EventMask::Read, 77, { onReadable, &latch }));
	const std::byte byte { 0x33 };
	REQUIRE(write(descriptors[1], &byte, 1) == 1);
	auto tokenFuture = latch.token.get_future();
	REQUIRE(tokenFuture.wait_for(2s) == std::future_status::ready);
	CHECK(tokenFuture.get() == 77);
	CHECK(loop->remove(readHandle));
	close(descriptors[0]);
	close(descriptors[1]);
#endif
	loop->stop();
	CHECK_FALSE(loop->running());
}

TEST_CASE("Polling event loop fires, repeats and cancels per-handle timers", "[platform][eventloop][timer]")
{
	using Loop = Elv::Util::PollingEventLoop;
	struct TimerLatch {
		std::atomic<int> count { 0 };
		std::promise<Loop::TimerEvent> first;
	};
	auto timerFired = +[](void* userData, const Loop::TimerEvent& event) {
		auto* latch = static_cast<TimerLatch*>(userData);
		if (latch->count.fetch_add(1) == 0) {
			try {
				latch->first.set_value(event);
			} catch (...) {
				// The one-shot value was already published.
			}
		}
	};

	auto loop = Euph::Platform::createPollingEventLoop();
	REQUIRE(loop != nullptr);
	REQUIRE(loop->isValid());

	TimerLatch oneShot;
	auto first = oneShot.first.get_future();
	const auto id = loop->addTimer(Elv::Io::InvalidNativeHandle, 10ms,
		{ timerFired, &oneShot });
	REQUIRE(id != 0);
	REQUIRE(first.wait_for(2s) == std::future_status::ready);
	const Loop::TimerEvent event = first.get();
	CHECK(event.id == id);
	CHECK(event.handle == Elv::Io::InvalidNativeHandle);
	CHECK(oneShot.count.load() == 1);

	// A repeating timer keeps firing until it is cancelled. Cancel from this thread; the loop
	// marshals the change and the callback runs on the loop thread.
	TimerLatch repeating;
	const auto repeatingId = loop->addTimer(Elv::Io::InvalidNativeHandle, 5ms,
		{ timerFired, &repeating }, 10ms);
	REQUIRE(repeatingId != 0);
	const auto deadline = std::chrono::steady_clock::now() + 2s;
	while (repeating.count.load() < 2 && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(2ms);
	}
	CHECK(repeating.count.load() >= 2);
	CHECK(loop->cancelTimer(repeatingId));
	const int settled = repeating.count.load();
	std::this_thread::sleep_for(40ms);
	CHECK(repeating.count.load() == settled);

	// Removing a handle cancels the timers registered for it, even when the handle itself was
	// never added to the poller. A timer-only handle is exactly the "per-handle" case.
	TimerLatch owned;
	const auto ownedId = loop->addTimer(static_cast<Elv::Io::NativeHandle>(4242), 20ms,
		{ timerFired, &owned });
	REQUIRE(ownedId != 0);
	CHECK(loop->remove(static_cast<Elv::Io::NativeHandle>(4242)));
	std::this_thread::sleep_for(50ms);
	CHECK(owned.count.load() == 0);

	// Cancellation interrupts the loop's in-flight poll wait, and the token observes it.
	const auto token = loop->cancellationToken();
	CHECK_FALSE(token.stop_requested());
	loop->cancel();
	const auto stopDeadline = std::chrono::steady_clock::now() + 2s;
	while (loop->running() && std::chrono::steady_clock::now() < stopDeadline) {
		std::this_thread::sleep_for(2ms);
	}
	CHECK_FALSE(loop->running());
	CHECK(token.stop_requested());
		CHECK(loop->addTimer(Elv::Io::InvalidNativeHandle, 1ms, { timerFired, &owned }) == 0);
	loop->stop();
}

TEST_CASE("kqueue backend is available only on BSD-like platforms", "[platform][kqueue]")
{
	auto poller = Euph::Platform::createEventPoller(Euph::Platform::PollerBackend::Kqueue);
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) \
	|| defined(__OpenBSD__) || defined(__DragonFly__)
	REQUIRE(poller != nullptr);
	CHECK(poller->isValid());
#else
	CHECK(poller == nullptr);
#endif
}

TEST_CASE("io_uring wrapper submits a NOP when available", "[platform][uring]")
{
	auto ring = Euph::Platform::createIoUringIfAvailable(16);
	if (!ring) {
		SUCCEED("io_uring is disabled on this machine");
		return;
	}
	REQUIRE(ring->isValid());
	REQUIRE(ring->queueDepth() >= 16);
	REQUIRE(ring->submitNop(1234));

	std::array<Elv::Io::AsyncCompletion, 1> completions {};
	const int completed = ring->wait(completions, 1s);
	REQUIRE(completed == 1);
	CHECK(completions[0].userData == 1234);
	CHECK(completions[0].result == 0);
}

TEST_CASE("IOCP is a safe unavailable stub outside Windows", "[platform][iocp]")
{
	Euph::Platform::Iocp iocp;
#if defined(_WIN32)
	CHECK(iocp.isValid());
#else
	CHECK_FALSE(iocp.isValid());
	CHECK(iocp.lastError() != 0);
#endif
	CHECK(iocp.backendName() != nullptr);
}

TEST_CASE("The select poller is the fallback that always exists", "[platform][select]")
{
	auto poller = Euph::Platform::createEventPoller(Euph::Platform::PollerBackend::Select);
#if defined(_WIN32)
	// Winsock's select exists but WSAPoll is the better answer; the backend reports itself invalid.
	CHECK(poller == nullptr);
#else
	REQUIRE(poller != nullptr);
	CHECK(poller->isValid());
	CHECK(std::string(poller->backendName()) == "select");
#endif
}

#if !defined(_WIN32)
TEST_CASE("The select poller reports readiness and honours a timeout", "[platform][select]")
{
	int pipeEnds[2] { -1, -1 };
	REQUIRE(pipe(pipeEnds) == 0);
	auto poller = Euph::Platform::createEventPoller(Euph::Platform::PollerBackend::Select);
	REQUIRE(poller != nullptr);
	REQUIRE(poller->add(pipeEnds[0], EventMask::Read, 0xABCDuLL));

	std::array<PollEvent, 4> events {};

	// Nothing written yet: a short timeout returns zero events rather than blocking.
	const int idle = poller->wait(events, 20ms);
	REQUIRE(idle == 0);

	const char byte = 'x';
	REQUIRE(write(pipeEnds[1], &byte, 1) == 1);
	const int ready = poller->wait(events, 250ms);
	REQUIRE(ready == 1);
	CHECK(events[0].handle == pipeEnds[0]);
	CHECK(events[0].token == 0xABCDuLL);
	CHECK(Elv::Io::hasEvent(events[0].events, EventMask::Read));

	// Removing the registration stops it being reported, even though the byte is still queued.
	REQUIRE(poller->remove(pipeEnds[0]));
	CHECK_FALSE(poller->remove(pipeEnds[0])); // second removal is a no-op, not a success
	CHECK(poller->wait(events, 10ms) == 0);

	char drained = 0;
	REQUIRE(read(pipeEnds[0], &drained, 1) == 1);
	CHECK(drained == 'x');
	close(pipeEnds[0]);
	close(pipeEnds[1]);
}

TEST_CASE("The select poller refuses what fd_set cannot represent", "[platform][select]")
{
	auto poller = Euph::Platform::createEventPoller(Euph::Platform::PollerBackend::Select);
	REQUIRE(poller != nullptr);

	int pipeEnds[2] { -1, -1 };
	REQUIRE(pipe(pipeEnds) == 0);
	REQUIRE(poller->add(pipeEnds[0], EventMask::Read, 1));
	// A duplicate registration is a caller bug the poller reports rather than silently merges.
	CHECK_FALSE(poller->add(pipeEnds[0], EventMask::Write, 2));
	// fd_set is a fixed bitmap; a descriptor beyond it would otherwise be dropped in silence.
	CHECK_FALSE(poller->add(100000, EventMask::Read, 3));
	close(pipeEnds[0]);
	close(pipeEnds[1]);
}

TEST_CASE("The factory falls back instead of returning nothing", "[platform][poller]")
{
	auto poller = Euph::Platform::createEventPoller(Euph::Platform::PollerBackend::Auto);
	REQUIRE(poller != nullptr);
	CHECK(poller->isValid());
	// On Linux the preferred backend is epoll; this only fails when epoll is denied, in which
	// case the fallback name is what shows up here.
	const std::string name(poller->backendName());
	CHECK((name == "epoll" || name == "kqueue" || name == "select"));
}
#endif

TEST_CASE("The async backend probe always answers with a usable path", "[platform][asyncio]")
{
	// io_uring when the kernel and the sandbox allow it, otherwise readiness I/O - and `None` only
	// when the process can poll no descriptors at all, which no supported platform does.
	const auto backend = Euph::Platform::selectAsyncIoBackend(8);
	CHECK(backend != Euph::Platform::AsyncIoBackend::None);

	// The probe has to agree with the helper it is made of: a ring when one initialises, a
	// worker pool otherwise.
	auto ring = Euph::Platform::createIoUringIfAvailable(8);
	CHECK(backend == (ring ? Euph::Platform::AsyncIoBackend::IoUring
						   : Euph::Platform::AsyncIoBackend::ThreadPool));

	// The pool is the fallback, so it has to exist independently of the ring.
	auto pool = Euph::Platform::createIoThreadPool(2);
	REQUIRE(pool != nullptr);
	const int answer = pool->enqueueSync([] { return 42; });
	CHECK(answer == 42);
}

#if defined(__linux__)
TEST_CASE("io_uring receives into a provided buffer ring", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	int sockets[2] { -1, -1 };
	REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
	Euph::Platform::IoUring ring(64);
	REQUIRE(ring.isValid());

	// Provided-buffer rings need kernel 5.19; an older kernel refuses the registration, and the
	// right answer there is to skip rather than to fail.
	if (!ring.registerProvidedBufferRing(8, 256, 7)) {
		close(sockets[0]);
		close(sockets[1]);
		SUCCEED("provided buffer rings are not supported by this kernel");
		return;
	}
	CHECK(ring.providedBufferCount() == 8);
	CHECK(ring.providedBufferSize() == 256);
	// The ring size has to be a power of two, because the kernel masks the id with `entries - 1`.
	CHECK_FALSE(ring.registerProvidedBufferRing(7, 256, 8));

	REQUIRE(ring.submitRecvBufferSelect(sockets[0], 256, 0, 7, 0x91u));
	const char payload[] = "hello ring";
	REQUIRE(write(sockets[1], payload, sizeof(payload) - 1) == sizeof(payload) - 1);

	std::array<Elv::Io::AsyncCompletion, 4> completions {};
	const int ready = ring.wait(completions, 2000ms);
	REQUIRE(ready == 1);
	CHECK(completions[0].userData == 0x91u);
	REQUIRE(completions[0].result == static_cast<int>(sizeof(payload) - 1));
	REQUIRE(completions[0].bufferId < 8);

	// The completion says *which* buffer was filled; that is the whole point of the ring.
	const std::span<std::byte> received = ring.providedBuffer(completions[0].bufferId);
	REQUIRE(received.size() == 256);
	CHECK(std::memcmp(received.data(), payload, sizeof(payload) - 1) == 0);

	// Returning it republishes the buffer; forgetting this drains the ring after `entries` reads.
	const std::uint16_t reused = completions[0].bufferId;
	REQUIRE(ring.returnProvidedBuffer(reused));
	CHECK_FALSE(ring.returnProvidedBuffer(200)); // out of range

	REQUIRE(ring.submitRecvBufferSelect(sockets[0], 256, 0, 7, 0x92u));
	REQUIRE(write(sockets[1], "again", 5) == 5);
	const int second = ring.wait(completions, 2000ms);
	REQUIRE(second == 1);
	CHECK(completions[0].result == 5);

	CHECK(ring.unregisterProvidedBufferRing());
	close(sockets[0]);
	close(sockets[1]);
}

TEST_CASE("io_uring drains a provided buffer ring that is never refilled", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	int sockets[2] { -1, -1 };
	REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
	Euph::Platform::IoUring ring(32);
	REQUIRE(ring.isValid());
	if (!ring.registerProvidedBufferRing(2, 64, 9)) {
		close(sockets[0]);
		close(sockets[1]);
		SUCCEED("provided buffer rings are not supported by this kernel");
		return;
	}

	// One buffer per completion, and the kernel does not put it back: a two-buffer ring serves
	// exactly two receives, which is the stall the README warns about.
	std::array<Elv::Io::AsyncCompletion, 2> completions {};
	std::uint16_t firstBuffer = 0;
	for (int round = 0; round < 2; ++round) {
		REQUIRE(ring.submitRecvBufferSelect(sockets[0], 64, 0, 9, 0xF0u));
		REQUIRE(write(sockets[1], "x", 1) == 1);
		REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
		REQUIRE(completions[0].result == 1);
		if (round == 0) firstBuffer = completions[0].bufferId;
	}

	REQUIRE(ring.submitRecvBufferSelect(sockets[0], 64, 0, 9, 0xF0u));
	REQUIRE(write(sockets[1], "y", 1) == 1);
	REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
	CHECK(completions[0].result == -ENOBUFS);

	// Republishing one buffer is what unsticks it - and the byte is still there to be read.
	REQUIRE(ring.returnProvidedBuffer(firstBuffer));
	REQUIRE(ring.submitRecvBufferSelect(sockets[0], 64, 0, 9, 0xF0u));
	REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
	CHECK(completions[0].result == 1);
	CHECK(completions[0].bufferId == firstBuffer);

	close(sockets[0]);
	close(sockets[1]);
}

TEST_CASE("io_uring sends and receives through msghdr", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	int sockets[2] { -1, -1 };
	REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
	Euph::Platform::IoUring ring(64);
	REQUIRE(ring.isValid());

	// sendmsg: the iovec is the caller's, and it has to outlive the submission.
	const char outgoing[] = "sendmsg payload";
	iovec outgoingVector { const_cast<char*>(outgoing), sizeof(outgoing) - 1 };
	msghdr sendHeader {};
	sendHeader.msg_iov = &outgoingVector;
	sendHeader.msg_iovlen = 1;
	REQUIRE(ring.submitSendmsg(sockets[1], &sendHeader, 0, 0xA1u));

	// recvmsg with buffer select: the kernel rewrites the iovec to the chosen provided buffer.
	REQUIRE(ring.registerProvidedBufferRing(4, 128, 3));
	char scratch[128] {};
	iovec incomingVector { scratch, sizeof(scratch) };
	msghdr receiveHeader {};
	receiveHeader.msg_iov = &incomingVector;
	receiveHeader.msg_iovlen = 1;
	REQUIRE(ring.submitRecvmsg(sockets[0], &receiveHeader, 0, 3, 0xA2u));

	std::array<Elv::Io::AsyncCompletion, 4> completions {};
	int collected = 0;
	for (int attempt = 0; attempt < 4 && collected < 2; ++attempt) {
		const int ready = ring.wait(std::span(completions).subspan(collected), 2000ms);
		if (ready < 0) break;
		collected += ready;
	}
	REQUIRE(collected == 2);

	// Order is not guaranteed; find the receive by token.
	const Elv::Io::AsyncCompletion* received = nullptr;
	for (int index = 0; index < collected; ++index) {
		if (completions[index].userData == 0xA2u) received = &completions[index];
	}
	REQUIRE(received != nullptr);
	REQUIRE(received->result == static_cast<int>(sizeof(outgoing) - 1));
	const std::span<std::byte> data = ring.providedBuffer(received->bufferId);
	CHECK(std::memcmp(data.data(), outgoing, sizeof(outgoing) - 1) == 0);

	close(sockets[0]);
	close(sockets[1]);
}

TEST_CASE("io_uring keeps one multishot accept producing connections", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	// A real listening socket: accept fills in the peer address for whichever connection it
	// reports, and a socketpair cannot model that.
	const int listener = socket(AF_INET, SOCK_STREAM, 0);
	REQUIRE(listener >= 0);
	sockaddr_in address {};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	REQUIRE(bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
	REQUIRE(listen(listener, 8) == 0);
	socklen_t addressLength = sizeof(address);
	REQUIRE(getsockname(listener, reinterpret_cast<sockaddr*>(&address), &addressLength) == 0);

	Euph::Platform::IoUring ring(32);
	REQUIRE(ring.isValid());
	REQUIRE(ring.submitAcceptMultishot(listener, nullptr, nullptr, 0xB1u));

	std::array<Elv::Io::AsyncCompletion, 4> completions {};
	std::array<int, 2> clients { -1, -1 };
	for (int index = 0; index < 2; ++index) {
		clients[index] = socket(AF_INET, SOCK_STREAM, 0);
		REQUIRE(clients[index] >= 0);
		REQUIRE(connect(clients[index], reinterpret_cast<sockaddr*>(&address),
					sizeof(address)) == 0);
		const int ready = ring.wait(std::span(completions).subspan(index, 1), 4000ms);
		REQUIRE(ready == 1);
		CHECK(completions[index].userData == 0xB1u);
		REQUIRE(completions[index].result >= 0);
		// Still armed after each connection: one submission served both, which is the point.
		CHECK(completions[index].more);
		close(completions[index].result);
	}

	// Closing the listener produces no completion at all, so a test that waited for one would
	// hang rather than assert: the request ends when the ring does.
	close(listener);
	for (const int client : clients) {
		if (client >= 0) close(client);
	}
}

TEST_CASE("io_uring serves a stream from one multishot receive", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	int sockets[2] { -1, -1 };
	REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
	Euph::Platform::IoUring ring(32);
	REQUIRE(ring.isValid());
	if (!ring.registerProvidedBufferRing(8, 64, 11)) {
		close(sockets[0]);
		close(sockets[1]);
		SUCCEED("provided buffer rings are not supported by this kernel");
		return;
	}

	// A multishot receive carries no buffer of its own, so arming it without a ring would fail
	// every completion with -ENOBUFS; the wrapper refuses the arm instead.
	CHECK_FALSE(ring.submitRecvMultishot(sockets[0], 12, 0, 0xC0u));
	REQUIRE(ring.submitRecvMultishot(sockets[0], 11, 0, 0xC1u));

	std::array<Elv::Io::AsyncCompletion, 4> completions {};
	const char first[] = "one";
	const char second[] = "two";
	REQUIRE(write(sockets[1], first, 3) == 3);
	REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
	CHECK(completions[0].userData == 0xC1u);
	REQUIRE(completions[0].result == 3);
	CHECK(completions[0].more);
	REQUIRE(completions[0].bufferId < 8);
	CHECK(std::memcmp(ring.providedBuffer(completions[0].bufferId).data(), first, 3) == 0);

	// The same submission takes the second chunk, and the kernel picks the next buffer by itself.
	REQUIRE(write(sockets[1], second, 3) == 3);
	REQUIRE(ring.wait(std::span(completions).subspan(1, 1), 4000ms) == 1);
	CHECK(completions[1].userData == 0xC1u);
	REQUIRE(completions[1].result == 3);
	CHECK(completions[1].more);
	REQUIRE(completions[1].bufferId < 8);
	CHECK(std::memcmp(ring.providedBuffer(completions[1].bufferId).data(), second, 3) == 0);

	// Republishing is only safe once the kernel says it is done with the buffer.
	for (const auto& completion : { completions[0], completions[1] }) {
		if (!completion.bufferMore) CHECK(ring.returnProvidedBuffer(completion.bufferId));
	}

	// End of stream ends the request: a completion without `more` and without a buffer.
	close(sockets[1]);
	REQUIRE(ring.wait(std::span(completions).subspan(2, 1), 4000ms) == 1);
	CHECK(completions[2].userData == 0xC1u);
	CHECK(completions[2].result == 0);
	CHECK_FALSE(completions[2].more);

	close(sockets[0]);
}

TEST_CASE("io_uring posts a zero-copy notification after the send result", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	// A TCP loopback pair: AF_UNIX has no zero-copy path at all, which the next case covers.
	const int listener = socket(AF_INET, SOCK_STREAM, 0);
	REQUIRE(listener >= 0);
	sockaddr_in address {};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	REQUIRE(bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
	REQUIRE(listen(listener, 4) == 0);
	socklen_t addressLength = sizeof(address);
	REQUIRE(getsockname(listener, reinterpret_cast<sockaddr*>(&address), &addressLength) == 0);
	const int client = socket(AF_INET, SOCK_STREAM, 0);
	REQUIRE(client >= 0);
	REQUIRE(connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
	const int server = accept(listener, nullptr, nullptr);
	REQUIRE(server >= 0);
	close(listener);

	Euph::Platform::IoUring ring(32);
	REQUIRE(ring.isValid());
	const char payload[] = "zerocopy payload";
	const auto bytes = std::as_bytes(std::span(payload, sizeof(payload) - 1));
	REQUIRE(ring.submitSendZc(server, bytes, 0, Euph::Platform::IoUring::zcReportUsage, 0xD1u));

	std::array<Elv::Io::AsyncCompletion, 4> completions {};
	REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
	// The result completion: the transfer happened, and `more` announces the notification.
	CHECK(completions[0].userData == 0xD1u);
	CHECK(completions[0].result == static_cast<int>(sizeof(payload) - 1));
	CHECK(completions[0].more);
	CHECK_FALSE(completions[0].notification);

	REQUIRE(ring.wait(std::span(completions).subspan(1, 1), 4000ms) == 1);
	// The notification is not a transfer: it says the buffer is free again, and with
	// `zcReportUsage` it says whether the kernel copied (loopback usually does) rather than
	// whether the send worked.
	CHECK(completions[1].userData == 0xD1u);
	CHECK(completions[1].notification);
	CHECK_FALSE(completions[1].more);
	CHECK((completions[1].result == 0
		|| completions[1].result == Euph::Platform::IoUring::zcCopied));

	char received[sizeof(payload)] {};
	REQUIRE(read(client, received, sizeof(received)) == static_cast<ssize_t>(sizeof(payload) - 1));
	CHECK(std::memcmp(received, payload, sizeof(payload) - 1) == 0);

	close(server);
	close(client);
}

TEST_CASE("io_uring notifies even when a zero-copy send fails", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	int sockets[2] { -1, -1 };
	REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
	Euph::Platform::IoUring ring(32);
	REQUIRE(ring.isValid());

	const char payload[] = "no zerocopy here";
	const auto bytes = std::as_bytes(std::span(payload, sizeof(payload) - 1));
	REQUIRE(ring.submitSendZc(sockets[0], bytes, 0, 0, 0xD2u));

	std::array<Elv::Io::AsyncCompletion, 4> completions {};
	REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
	// AF_UNIX has no MSG_ZEROCOPY path, so the result completion carries the error - the
	// descriptor is fine, the feature is not.
	CHECK(completions[0].userData == 0xD2u);
	CHECK(completions[0].result < 0);
	CHECK(completions[0].more);

	// The notification arrives anyway. A caller that waited only for it would hang; a caller that
	// counted one completion per submission would desynchronise on the very first send.
	REQUIRE(ring.wait(std::span(completions).subspan(1, 1), 4000ms) == 1);
	CHECK(completions[1].notification);
	CHECK_FALSE(completions[1].more);

	close(sockets[0]);
	close(sockets[1]);
}

TEST_CASE("io_uring can run with a submission-queue polling thread", "[platform][io_uring]")
{
	Euph::Platform::IoUringOptions options;
	options.entries = 8;
	options.sqPoll = true;
	options.sqThreadIdleMs = 50;

	Euph::Platform::IoUring ring(options);
	if (!ring.isValid()) {
		// SQPOLL needed CAP_SYS_ADMIN before kernel 5.13 and containers can refuse it; that is
		// the same shape as a blocked `io_uring_setup`, so the fallback path is unchanged.
		SUCCEED("SQPOLL is not permitted here: " << ring.lastError());
		return;
	}
	CHECK(ring.sqPollEnabled());
	// The only flag requested was SQPOLL, so a non-zero word is that bit and nothing invented.
	CHECK(ring.setupFlags() != 0);

	// The kernel thread drains the SQ, so `submit()` may return zero; the completion still comes.
	REQUIRE(ring.submitNop(0xE1u));
	std::array<Elv::Io::AsyncCompletion, 1> completions {};
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].userData == 0xE1u);
	CHECK(completions[0].result == 0);
}

TEST_CASE("io_uring accepts straight into a fixed-file table", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	const int listener = socket(AF_INET, SOCK_STREAM, 0);
	REQUIRE(listener >= 0);
	sockaddr_in address {};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	REQUIRE(bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
	REQUIRE(listen(listener, 8) == 0);
	socklen_t addressLength = sizeof(address);
	REQUIRE(getsockname(listener, reinterpret_cast<sockaddr*>(&address), &addressLength) == 0);

	Euph::Platform::IoUring ring(32);
	REQUIRE(ring.isValid());
	// There is nowhere to put a connection without a table, and arming the request anyway would
	// hide that behind a failing completion.
	CHECK_FALSE(ring.submitAcceptMultishotDirect(listener, nullptr, nullptr, 0xB0u));

	const int slots[4] = { -1, -1, -1, -1 };
	if (!ring.registerFiles(slots)) {
		close(listener);
		SUCCEED("fixed files are not supported by this kernel");
		return;
	}
	CHECK(ring.fileCount() == 4);
	// An index outside the table is a caller bug, not something to discover from a completion.
	CHECK_FALSE(ring.submitAcceptDirect(listener, nullptr, nullptr, 9, 0xB1u));

	// Single-shot accept into a slot of our choosing.
	REQUIRE(ring.submitAcceptDirect(listener, nullptr, nullptr, 2, 0xB2u));
	const int client = socket(AF_INET, SOCK_STREAM, 0);
	REQUIRE(client >= 0);
	REQUIRE(connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
	std::array<Elv::Io::AsyncCompletion, 2> completions {};
	REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
	CHECK(completions[0].userData == 0xB2u);
	// The explicit form reports 0, not the index it was given: the caller chose the slot, and the
	// check that the connection really landed there is the receive below.
	REQUIRE(completions[0].result == 0);

	// Receive and reply through the slot.
	REQUIRE(write(client, "fixed slot", 10) == 10);
	std::byte incoming[32] {};
	REQUIRE(ring.submitRecvFixedFile(2, std::span(incoming), 0, 0xB3u));
	REQUIRE(ring.wait(std::span(completions).subspan(1, 1), 4000ms) == 1);
	REQUIRE(completions[1].result == 10);
	CHECK(std::memcmp(incoming, "fixed slot", 10) == 0);

	const char reply[] = "pong";
	REQUIRE(ring.submitSendFixedFile(2, std::as_bytes(std::span(reply, 4)), 0, 0xB4u));
	REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
	CHECK(completions[0].result == 4);
	char echo[8] {};
	REQUIRE(read(client, echo, 4) == 4);
	CHECK(std::memcmp(echo, "pong", 4) == 0);

	// Freeing the slot is an operation, not a `close`: the number is an index.
	REQUIRE(ring.submitCloseDirect(2, 0xB5u));
	REQUIRE(ring.wait(std::span(completions).subspan(1, 1), 4000ms) == 1);
	CHECK(completions[1].result == 0);
	CHECK_FALSE(ring.submitCloseDirect(9, 0xB6u));

	// The same call with the sentinel lets the kernel pick a slot - and then it does report which.
	REQUIRE(ring.submitAcceptDirect(listener, nullptr, nullptr,
		Euph::Platform::IoUring::allocFileIndex, 0xB9u));
	const int allocated = socket(AF_INET, SOCK_STREAM, 0);
	REQUIRE(allocated >= 0);
	REQUIRE(connect(allocated, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
	REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
	CHECK(completions[0].userData == 0xB9u);
	REQUIRE(completions[0].result >= 0);
	CHECK(completions[0].result < 4);
	REQUIRE(ring.submitCloseDirect(static_cast<unsigned>(completions[0].result), 0xBAu));
	REQUIRE(ring.wait(std::span(completions).subspan(1, 1), 4000ms) == 1);
	CHECK(completions[1].result == 0);
	close(allocated);

	// And the multishot form keeps handing out the free slots.
	REQUIRE(ring.submitAcceptMultishotDirect(listener, nullptr, nullptr, 0xB7u));
	std::array<int, 2> clients { -1, -1 };
	for (int index = 0; index < 2; ++index) {
		clients[index] = socket(AF_INET, SOCK_STREAM, 0);
		REQUIRE(clients[index] >= 0);
		REQUIRE(connect(clients[index], reinterpret_cast<sockaddr*>(&address),
					sizeof(address)) == 0);
		REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
		CHECK(completions[0].userData == 0xB7u);
		REQUIRE(completions[0].result >= 0);
		CHECK(completions[0].result < 4);
		CHECK(completions[0].more);
		REQUIRE(ring.submitCloseDirect(static_cast<unsigned>(completions[0].result), 0xB8u));
		REQUIRE(ring.wait(std::span(completions).subspan(1, 1), 4000ms) == 1);
		CHECK(completions[1].result == 0);
	}

	CHECK(ring.unregisterFiles());
	CHECK(ring.fileCount() == 0);
	for (const int descriptor : clients) {
		if (descriptor >= 0) close(descriptor);
	}
	close(client);
	close(listener);
}

TEST_CASE("io_uring ends a multishot accept when the file table is full", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	const int listener = socket(AF_INET, SOCK_STREAM, 0);
	REQUIRE(listener >= 0);
	sockaddr_in address {};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	REQUIRE(bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
	REQUIRE(listen(listener, 8) == 0);
	socklen_t addressLength = sizeof(address);
	REQUIRE(getsockname(listener, reinterpret_cast<sockaddr*>(&address), &addressLength) == 0);

	Euph::Platform::IoUring ring(16);
	REQUIRE(ring.isValid());
	const int slot[1] = { -1 };
	if (!ring.registerFiles(slot)) {
		close(listener);
		SUCCEED("fixed files are not supported by this kernel");
		return;
	}
	REQUIRE(ring.submitAcceptMultishotDirect(listener, nullptr, nullptr, 0xA1u));

	std::array<Elv::Io::AsyncCompletion, 1> completions {};
	const int first = socket(AF_INET, SOCK_STREAM, 0);
	REQUIRE(first >= 0);
	REQUIRE(connect(first, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].result == 0); // the only slot, allocated and reported
	CHECK(completions[0].more);

	// The table has one slot and it is taken; the next connection ends the request with -ENFILE
	// rather than being accepted into nowhere.
	const int second = socket(AF_INET, SOCK_STREAM, 0);
	REQUIRE(second >= 0);
	REQUIRE(connect(second, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].result == -ENFILE);
	CHECK_FALSE(completions[0].more);

	close(second);
	close(first);
	CHECK(ring.unregisterFiles());
	close(listener);
}

TEST_CASE("io_uring links a dependent request to the one before it", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	Euph::Platform::IoUring ring(16);
	REQUIRE(ring.isValid());
	std::byte buffer[8] {};
	std::array<Elv::Io::AsyncCompletion, 2> completions {};

	// A head that fails: the dependent is never executed, it is completed as cancelled.
	REQUIRE(ring.submitRead(-1, std::span(buffer), 0, 0x71u));
	REQUIRE(ring.linkLastQueued());
	REQUIRE(ring.submitNop(0x72u));
	REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
	CHECK(completions[0].userData == 0x71u);
	CHECK(completions[0].result == -EBADF);
	REQUIRE(ring.wait(std::span(completions).subspan(1, 1), 4000ms) == 1);
	CHECK(completions[1].userData == 0x72u);
	CHECK(completions[1].result == -ECANCELED);

	// A hard link runs the chain anyway and reports both failures.
	REQUIRE(ring.submitRead(-1, std::span(buffer), 0, 0x73u));
	REQUIRE(ring.linkLastQueued(true));
	REQUIRE(ring.submitNop(0x74u));
	REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
	CHECK(completions[0].result == -EBADF);
	REQUIRE(ring.wait(std::span(completions).subspan(1, 1), 4000ms) == 1);
	CHECK(completions[1].userData == 0x74u);
	CHECK(completions[1].result == 0);

	// The tracker does not outlive a submission: the SQE slots belong to the kernel again, so a
	// link applied afterwards would land in a slot that may already be someone else's request.
	REQUIRE(ring.submitNop(0x75u));
	REQUIRE(ring.submit() == 1);
	CHECK_FALSE(ring.linkLastQueued());
	REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
	CHECK(completions[0].userData == 0x75u);
}

TEST_CASE("io_uring receives a bundle into consecutive provided buffers", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	int sockets[2] { -1, -1 };
	REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
	Euph::Platform::IoUring ring(32);
	REQUIRE(ring.isValid());
	if (!ring.registerProvidedBufferRing(8, 16, 41)) {
		close(sockets[0]);
		close(sockets[1]);
		SUCCEED("provided buffer rings are not supported by this kernel");
		return;
	}

	// A bundle is a buffer-select operation, so it needs the ring like every other form.
	CHECK_FALSE(ring.submitRecvBundles(sockets[0], 42, 0, 0xE0u));

	const char payload[] = "0123456789abcdefghijklmn"; // 24 bytes over 16-byte buffers
	REQUIRE(strlen(payload) == 24);
	REQUIRE(ring.submitRecvBundles(sockets[0], 41, 0, 0xE1u));
	REQUIRE(write(sockets[1], payload, 24) == 24);

	std::array<Elv::Io::AsyncCompletion, 2> completions {};
	REQUIRE(ring.wait(std::span(completions).subspan(0, 1), 4000ms) == 1);
	CHECK(completions[0].userData == 0xE1u);
	// Measured on 6.18: `result` is the byte count, not the buffer count the kernel header
	// comment describes, and `bufferId` is the first of the run.
	REQUIRE(completions[0].result == 24);
	CHECK(ring.bundledBufferCount(completions[0]) == 2);
	const std::uint16_t first = completions[0].bufferId;
	REQUIRE(first + 2 <= 8);
	// The first buffer is full, the second holds the remainder - which is what makes rounding up
	// the byte count the exact number of buffers.
	CHECK(std::memcmp(ring.providedBuffer(first).data(), payload, 16) == 0);
	CHECK(std::memcmp(ring.providedBuffer(first + 1).data(), payload + 16, 8) == 0);

	// Both were consumed; nothing returns them automatically.
	for (std::uint16_t id = first; id < first + 2; ++id) {
		CHECK(ring.returnProvidedBuffer(id));
	}
	REQUIRE(ring.submitRecvBufferSelect(sockets[0], 16, 0, 41, 0xE2u));
	REQUIRE(write(sockets[1], "tail", 4) == 4);
	REQUIRE(ring.wait(std::span(completions).subspan(1, 1), 4000ms) == 1);
	CHECK(completions[1].result == 4);

	close(sockets[0]);
	close(sockets[1]);
}

TEST_CASE("io_uring sends a published batch as one bundle", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	int sockets[2] { -1, -1 };
	REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
	Euph::Platform::IoUring ring(32);
	REQUIRE(ring.isValid());
	if (!ring.registerProvidedBufferRing(2, 8, 51)) {
		close(sockets[0]);
		close(sockets[1]);
		SUCCEED("provided buffer rings are not supported by this kernel");
		return;
	}

	// The batch is whatever is published: the kernel sends whole buffers at the published length,
	// so an app publishes exactly what it means to send.
	std::memcpy(ring.providedBuffer(0).data(), "AAA", 3);
	std::memcpy(ring.providedBuffer(1).data(), "BB", 2);
	REQUIRE(ring.submitSendBundles(sockets[0], 51, 0, 0xF1u));

	std::array<Elv::Io::AsyncCompletion, 1> completions {};
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].userData == 0xF1u);
	// Two 8-byte buffers went out whole: the byte count covers the padding too.
	CHECK(completions[0].result == 16);
	CHECK(ring.bundledBufferCount(completions[0]) == 2);

	char echo[32] {};
	REQUIRE(read(sockets[1], echo, 16) == 16);
	CHECK(std::memcmp(echo, "AAA", 3) == 0);
	CHECK(std::memcmp(echo + 8, "BB", 2) == 0);

	close(sockets[0]);
	close(sockets[1]);
}

TEST_CASE("io_uring fills one provided buffer incrementally", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	int sockets[2] { -1, -1 };
	REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
	Euph::Platform::IoUring ring(32);
	REQUIRE(ring.isValid());
	if (!ring.registerProvidedBufferRing(2, 64, 61, true)) {
		close(sockets[0]);
		close(sockets[1]);
		SUCCEED("incremental provided buffer rings are not supported by this kernel");
		return;
	}
	CHECK(ring.providedBufferIncremental());
	REQUIRE(ring.submitRecvMultishot(sockets[0], 61, 0, 0x91u));

	std::array<Elv::Io::AsyncCompletion, 1> completions {};
	const char stream[] = "0123456789abcdefghijABCDEFGHIJ";
	for (int round = 0; round < 3; ++round) {
		REQUIRE(write(sockets[1], stream + round * 10, 10) == 10);
		REQUIRE(ring.wait(completions, 4000ms) == 1);
		CHECK(completions[0].result == 10);
		// The kernel keeps the buffer and appends: three completions, one buffer.
		CHECK(completions[0].bufferId == 0);
		CHECK(completions[0].bufferMore);
		// The completion carries no offset, so the fill cursor is the only way to the new bytes.
		CHECK(ring.providedBufferUsed(0) == static_cast<unsigned>(10 * (round + 1)));
	}
	const std::span<std::byte> filled = ring.providedBuffer(0);
	CHECK(std::memcmp(filled.data(), stream, 30) == 0);
	CHECK(ring.providedBufferUsed(1) == 0);

	// Republishing hands the buffer back and restarts its cursor.
	REQUIRE(ring.returnProvidedBuffer(0));
	CHECK(ring.providedBufferUsed(0) == 0);

	close(sockets[0]);
	close(sockets[1]);
}

TEST_CASE("io_uring signals a readiness poller through an eventfd", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	const int counter = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	REQUIRE(counter >= 0);
	Euph::Platform::IoUring ring(16);
	REQUIRE(ring.isValid());
	REQUIRE(ring.registerEventFd(counter));
	CHECK(ring.eventFd() == counter);

	auto poller = Euph::Platform::createEventPoller(Euph::Platform::PollerBackend::Auto);
	REQUIRE(poller != nullptr);
	REQUIRE(poller->add(counter, EventMask::Read, 0x80u));

	std::array<PollEvent, 4> events {};
	CHECK(poller->isValid());
	// Nothing has completed yet, so the wait times out instead of reporting readiness.
	CHECK(poller->wait(events, 20ms) == 0);

	// The kernel signals as it posts the completion, so the loop sees readiness even though the
	// CQE has not been reaped yet - which is the whole point of the event descriptor.
	REQUIRE(ring.submitNop(0x81u));
	REQUIRE(ring.submit() == 1);
	const int ready = poller->wait(events, 4000ms);
	REQUIRE(ready == 1);
	CHECK(events[0].handle == counter);
	CHECK(Elv::Io::hasEvent(events[0].events, EventMask::Read));

	std::uint64_t signals = 0;
	REQUIRE(read(counter, &signals, sizeof(signals)) == static_cast<ssize_t>(sizeof(signals)));
	CHECK(signals >= 1);

	std::array<Elv::Io::AsyncCompletion, 1> completions {};
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].userData == 0x81u);

	CHECK(poller->remove(counter));
	CHECK(ring.unregisterEventFd());
	CHECK(ring.eventFd() == -1);
	close(counter);
}

TEST_CASE("io_uring opens a file into a slot and reads it back", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	char path[] = "/tmp/euphemy_uring_open_XXXXXX";
	const int seeded = mkstemp(path);
	REQUIRE(seeded >= 0);
	REQUIRE(write(seeded, "direct payload", 14) == 14);
	close(seeded);

	Euph::Platform::IoUring ring(16);
	REQUIRE(ring.isValid());
	const int slots[2] = { -1, -1 };
	if (!ring.registerFiles(slots)) {
		unlink(path);
		SUCCEED("fixed files are not supported by this kernel");
		return;
	}

	REQUIRE(ring.submitOpenDirect(AT_FDCWD, path, O_RDONLY, 0,
		Euph::Platform::IoUring::allocFileIndex, 0x71u));
	std::array<Elv::Io::AsyncCompletion, 1> completions {};
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].userData == 0x71u);
	REQUIRE(completions[0].result >= 0);
	REQUIRE(completions[0].result < 2);
	const unsigned slot = static_cast<unsigned>(completions[0].result);

	std::byte content[32] {};
	REQUIRE(ring.submitReadFixedFile(slot, std::span(content), 0, 0x72u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	REQUIRE(completions[0].result == 14);
	CHECK(std::memcmp(content, "direct payload", 14) == 0);

	// statx has no direct form - addressed at a slot it answers -EBADF - so it takes the path.
	struct statx stats {};
	REQUIRE(ring.submitStatx(AT_FDCWD, path, 0, STATX_SIZE, &stats, 0x73u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].result == 0);
	CHECK(stats.stx_size == 14);

	REQUIRE(ring.submitCloseDirect(slot, 0x74u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].result == 0);

	CHECK(ring.unregisterFiles());
	unlink(path);
}

TEST_CASE("io_uring cancels a request by its token", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	int pipeFds[2] { -1, -1 };
	REQUIRE(pipe(pipeFds) == 0);
	Euph::Platform::IoUring ring(16);
	REQUIRE(ring.isValid());
	REQUIRE(ring.submitPollAdd(pipeFds[0], EventMask::Read, 0xCAFEu));
	REQUIRE(ring.submitCancel(0xCAFEu, 0xC1u));

	std::array<Elv::Io::AsyncCompletion, 1> completions {};
	int targetResult = 0;
	int cancelResult = 0;
	for (int round = 0; round < 2; ++round) {
		REQUIRE(ring.wait(completions, 4000ms) == 1);
		// Order between the cancel and its target is not guaranteed.
		if (completions[0].userData == 0xCAFEu) {
			targetResult = completions[0].result;
		} else {
			cancelResult = completions[0].result;
		}
	}
	CHECK(cancelResult == 0);
	CHECK(targetResult == -ECANCELED);

	// Cancelling something that is already gone is reported, not ignored.
	REQUIRE(ring.submitCancel(0xCAFEu, 0xC2u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].result == -ENOENT);

	close(pipeFds[0]);
	close(pipeFds[1]);
}

TEST_CASE("io_uring posts a completion into another ring", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	Euph::Platform::IoUring sender(8);
	Euph::Platform::IoUring receiver(8);
	REQUIRE(sender.isValid());
	REQUIRE(receiver.isValid());
	REQUIRE(sender.ringFd() >= 0);
	REQUIRE(receiver.ringFd() >= 0);
	CHECK(sender.ringFd() != receiver.ringFd());

	REQUIRE(sender.submitMsgRing(receiver.ringFd(), 42u, 0xDEADBEEFu, 0x11u));
	std::array<Elv::Io::AsyncCompletion, 1> completions {};
	REQUIRE(sender.wait(completions, 4000ms) == 1);
	CHECK(completions[0].userData == 0x11u);
	CHECK(completions[0].result == 0);

	REQUIRE(receiver.wait(completions, 4000ms) == 1);
	// The target sees the payload as its result and the data as its user data - that is the whole
	// message, and it is why two rings need no pipe between them.
	CHECK(completions[0].userData == 0xDEADBEEFu);
	CHECK(completions[0].result == 42);
}

TEST_CASE("io_uring waits on a futex without a thread", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	Euph::Platform::IoUring ring(16);
	REQUIRE(ring.isValid());
	std::array<Elv::Io::AsyncCompletion, 1> completions {};

	// The value moved, so the wait must not park: it reports the mismatch at once.
	std::uint32_t word = 5;
	REQUIRE(ring.submitFutexWait(&word, 7, Euph::Platform::FutexDomain::Private32, 0x31u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].userData == 0x31u);
	CHECK(completions[0].result == -EAGAIN);

	// A wake with nobody parked is not an error; it reports how many it moved.
	REQUIRE(ring.submitFutexWake(&word, 1, Euph::Platform::FutexDomain::Private32, 0x32u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].result == 0);

	// A real pair, queued in order: the wait parks, the wake releases it.
	word = 0;
	REQUIRE(ring.submitFutexWait(&word, 0, Euph::Platform::FutexDomain::Private32, 0x33u));
	REQUIRE(ring.submitFutexWake(&word, 1, Euph::Platform::FutexDomain::Private32, 0x34u));
	int waitResult = 0;
	int wakeResult = 0;
	for (int round = 0; round < 2; ++round) {
		REQUIRE(ring.wait(completions, 4000ms) == 1);
		if (completions[0].userData == 0x33u) {
			waitResult = completions[0].result;
		} else {
			wakeResult = completions[0].result;
		}
	}
	CHECK(waitResult == 0);
	CHECK(wakeResult == 1);
}

TEST_CASE("io_uring reaps a child with waitid", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	// The child exits immediately, so the completion is the exit status rather than a thread.
	const pid_t child = fork();
	REQUIRE(child >= 0);
	if (child == 0) _exit(0);

	Euph::Platform::IoUring ring(8);
	REQUIRE(ring.isValid());
	siginfo_t info {};
	REQUIRE(ring.submitWaitid(P_PID, static_cast<int>(child), &info, WEXITED, 0x51u));
	std::array<Elv::Io::AsyncCompletion, 1> completions {};
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].userData == 0x51u);
	CHECK(completions[0].result == 0);
	CHECK(info.si_pid == child);
	CHECK(info.si_status == 0);
}

TEST_CASE("io_uring fills fixed-file slots from the kernel side", "[platform][io_uring]")
{
	if (!Euph::Platform::IoUring::runtimeAvailable()) {
		SUCCEED("io_uring is unavailable in this environment; the factory falls back");
		return;
	}

	Euph::Platform::IoUring ring(16);
	REQUIRE(ring.isValid());
	const int slots[4] = { -1, -1, -1, -1 };
	if (!ring.registerFiles(slots)) {
		SUCCEED("fixed files are not supported by this kernel");
		return;
	}
	std::array<Elv::Io::AsyncCompletion, 1> completions {};

	// A socket created straight into slot 0; naming the slot reports 0.
	REQUIRE(ring.submitSocketDirect(AF_INET, SOCK_STREAM, 0, 0, 0, 0x61u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].result == 0);

	// Installing it as a descriptor does not empty the slot: both names refer to the socket.
	REQUIRE(ring.submitFixedFdInstall(0, true, 0x62u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	const int installed = completions[0].result;
	REQUIRE(installed >= 0);
	int type = 0;
	socklen_t typeLength = sizeof(type);
	REQUIRE(getsockopt(installed, SOL_SOCKET, SO_TYPE, &type, &typeLength) == 0);
	CHECK(type == SOCK_STREAM);
	close(installed);
	REQUIRE(ring.submitCloseDirect(0, 0x63u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].result == 0);

	// The allocating form reports the slot it took.
	REQUIRE(ring.submitSocketDirectAlloc(AF_INET, SOCK_DGRAM, 0, 0, 0x64u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	REQUIRE(completions[0].result >= 0);
	REQUIRE(completions[0].result < 4);
	const unsigned allocated = static_cast<unsigned>(completions[0].result);
	REQUIRE(ring.submitCloseDirect(allocated, 0x65u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].result == 0);

	// files_update rewrites a slot in place, and the result is how many slots it updated.
	char path[] = "/tmp/euphemy_uring_update_XXXXXX";
	const int seeded = mkstemp(path);
	REQUIRE(seeded >= 0);
	REQUIRE(write(seeded, "updated slot", 12) == 12);
	close(seeded);
	const int opened = open(path, O_RDONLY);
	REQUIRE(opened >= 0);
	int fds[1] = { opened };
	REQUIRE(ring.submitFilesUpdate(std::span(fds), 3, 0x66u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	CHECK(completions[0].result == 1);

	std::byte content[32] {};
	REQUIRE(ring.submitReadFixedFile(3, std::span(content), 0, 0x67u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	REQUIRE(completions[0].result == 12);
	CHECK(std::memcmp(content, "updated slot", 12) == 0);

	REQUIRE(ring.submitCloseDirect(3, 0x68u));
	REQUIRE(ring.wait(completions, 4000ms) == 1);
	close(opened);
	CHECK(ring.unregisterFiles());
	unlink(path);
}
#endif
