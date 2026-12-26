#ifndef ELVNETCONGESTION_HPP
#define ELVNETCONGESTION_HPP
/**
 * @file ElvNetCongestion.hpp
 * @brief Pluggable send-rate and retransmission-timer policy.
 *
 * Reliable UDP needs two related decisions: when a reliable packet should be
 * retransmitted, and how many bytes may be in flight. Both are policy, not
 * protocol structure, so the session delegates them to this interface.
 *
 * The default `NullCongestion` permits every send and uses a fixed RTO, which
 * is appropriate for tests and low-rate control traffic. `FixedRateCongestion`
 * adds a simple per-peer token bucket and is the first production default.
 */
#include <Elvavena/Net/ElvNetTypes.hpp>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace Elv {
namespace Net {

/**
 * @class CongestionController
 * @brief Interface for send pacing and retransmission timeouts.
 *
 * Implementations are called from the session thread only.
 */
class CongestionController {
public:
	/** @brief Virtual destructor. */
	virtual ~CongestionController() = default;

	/**
	 * @brief Returns whether a datagram of @p bytes may be sent now.
	 * @param peer Destination peer.
	 * @param bytes Datagram size including headers.
	 * @param now Current session time.
	 * @return True when the send is allowed.
	 */
	[[nodiscard]] virtual bool canSend(PeerId peer, std::size_t bytes, TimePoint now) = 0;

	/**
	 * @brief Records a datagram handed to the transport.
	 * @param peer Destination peer.
	 * @param bytes Datagram size.
	 * @param now Current session time.
	 */
	virtual void onSent(PeerId peer, std::size_t bytes, TimePoint now) = 0;

	/**
	 * @brief Records an acknowledgement.
	 * @param peer Peer that acknowledged.
	 * @param bytes Acknowledged payload size.
	 * @param rtt Measured round-trip time.
	 */
	virtual void onAcked(PeerId peer, std::size_t bytes, NetDuration rtt) = 0;

	/**
	 * @brief Records a drop or retransmission timeout.
	 * @param peer Affected peer.
	 * @param bytes Payload size.
	 */
	virtual void onLost(PeerId peer, std::size_t bytes) = 0;

	/**
	 * @brief Returns the retransmission timeout for a peer.
	 * @param peer Peer to query.
	 * @return Time to wait before resending a reliable datagram.
	 */
	[[nodiscard]] virtual NetDuration retransmissionTimeout(PeerId peer) const = 0;

	/** @brief Resets all per-peer state. */
	virtual void reset() = 0;
};

/**
 * @class NullCongestion
 * @brief Unrestricted send policy with a fixed retransmission timeout.
 */
class NullCongestion final : public CongestionController {
public:
	/**
	 * @brief Creates an unrestricted policy.
	 * @param retransmissionTimeout Fixed RTO; must be positive.
	 */
	explicit NullCongestion(NetDuration retransmissionTimeout = std::chrono::milliseconds(200))
		: timeout(retransmissionTimeout > NetDuration::zero()
			? retransmissionTimeout : std::chrono::milliseconds(200)) {}

	/** @brief Always allows a send. */
	[[nodiscard]] bool canSend(PeerId, std::size_t, TimePoint) override { return true; }

	/** @brief Ignores send bookkeeping. */
	void onSent(PeerId, std::size_t, TimePoint) override {}

	/** @brief Ignores acknowledgements. */
	void onAcked(PeerId, std::size_t, NetDuration) override {}

	/** @brief Ignores losses. */
	void onLost(PeerId, std::size_t) override {}

	/** @brief Returns the configured fixed RTO. */
	[[nodiscard]] NetDuration retransmissionTimeout(PeerId) const override { return timeout; }

	/** @brief No per-peer state to reset. */
	void reset() override {}

private:
	NetDuration timeout; ///< Fixed retransmission timeout.
};

/**
 * @class FixedRateCongestion
 * @brief Per-peer token-bucket pacing with a fixed retransmission timeout.
 *
 * The bucket refills at @p bytesPerSecond and holds a quarter-second burst.
 * This is deliberately simple: enough to stop a session from flooding a link,
 * with the interface left open for a real RTT-driven controller later.
 */
class FixedRateCongestion final : public CongestionController {
public:
	/**
	 * @brief Creates a paced policy.
	 * @param bytesPerSecond Sustained send rate per peer; must be positive.
	 * @param retransmissionTimeout Fixed RTO; must be positive.
	 */
	explicit FixedRateCongestion(std::size_t bytesPerSecond = 64 * 1024,
		NetDuration retransmissionTimeout = std::chrono::milliseconds(200))
		: rate(std::max<std::size_t>(bytesPerSecond, 1)),
		  timeout(retransmissionTimeout > NetDuration::zero()
			? retransmissionTimeout : std::chrono::milliseconds(200)),
		  burst(std::max<std::size_t>(rate / 4, 1)) {}

	/** @brief Checks the peer's bucket without consuming it. */
	[[nodiscard]] bool canSend(PeerId peer, std::size_t bytes, TimePoint now) override {
		Bucket& bucket = bucketFor(peer, now);
		refill(bucket, now);
		return bucket.tokens >= static_cast<double>(bytes);
	}

	/** @brief Consumes tokens for a sent datagram. */
	void onSent(PeerId peer, std::size_t bytes, TimePoint now) override {
		Bucket& bucket = bucketFor(peer, now);
		refill(bucket, now);
		bucket.tokens = std::max(0.0, bucket.tokens - static_cast<double>(bytes));
	}

	/** @brief Acknowledgements do not currently change the rate. */
	void onAcked(PeerId, std::size_t, NetDuration) override {}

	/** @brief Losses do not currently change the rate. */
	void onLost(PeerId, std::size_t) override {}

	/** @brief Returns the configured fixed RTO. */
	[[nodiscard]] NetDuration retransmissionTimeout(PeerId) const override { return timeout; }

	/** @brief Drops all peer buckets. */
	void reset() override { buckets.clear(); }

private:
	/** @brief Per-peer token bucket. */
	struct Bucket {
		double tokens = 0.0;  ///< Available bytes.
		TimePoint updated {}; ///< Last refill time.
	};

	/**
	 * @brief Finds or creates a bucket initialized to a full burst.
	 * @param peer Peer key.
	 * @param now Current time.
	 * @return Reference to the bucket.
	 */
	Bucket& bucketFor(PeerId peer, TimePoint now) {
		auto [iterator, inserted] = buckets.try_emplace(peer);
		if (inserted) {
			iterator->second.tokens = static_cast<double>(burst);
			iterator->second.updated = now;
		}
		return iterator->second;
	}

	/**
	 * @brief Refills a bucket based on elapsed time.
	 * @param bucket Bucket to refill.
	 * @param now Current time.
	 */
	void refill(Bucket& bucket, TimePoint now) {
		if (now <= bucket.updated) return;
		const double seconds = std::chrono::duration<double>(now - bucket.updated).count();
		bucket.tokens = std::min(static_cast<double>(burst),
			bucket.tokens + seconds * static_cast<double>(rate));
		bucket.updated = now;
	}

	std::size_t rate;                            ///< Bytes per second.
	NetDuration timeout;                         ///< Fixed RTO.
	std::size_t burst;                           ///< Bucket capacity in bytes.
	std::unordered_map<PeerId, Bucket> buckets;  ///< Per-peer state.
};

/**
 * @struct AdaptiveCongestionConfig
 * @brief Tuning bounds for @ref AdaptiveCongestion.
 */
struct AdaptiveCongestionConfig {
	/// @brief Floor send rate per peer in bytes per second.
	std::size_t minBytesPerSecond = 8 * 1024;
	/// @brief Ceiling send rate per peer in bytes per second.
	std::size_t maxBytesPerSecond = 2 * 1024 * 1024;
	/// @brief Starting send rate per peer in bytes per second.
	std::size_t initialBytesPerSecond = 64 * 1024;
	/// @brief Rate step added per acknowledgement when RTT is below @ref rttThreshold.
	std::size_t additiveIncreaseBytesPerSecond = 8 * 1024;
	/// @brief Multiplier applied to the rate on packet loss, clamped to `(0, 1)`.
	double multiplicativeDecrease = 0.7;
	/// @brief RTT threshold below which acknowledgements ramp the send rate upward.
	NetDuration rttThreshold = std::chrono::milliseconds(150);
	/// @brief Minimum computed retransmission timeout.
	NetDuration minRto = std::chrono::milliseconds(50);
	/// @brief Maximum computed retransmission timeout.
	NetDuration maxRto = std::chrono::milliseconds(2000);
	/// @brief Starting retransmission timeout before the first RTT sample arrives.
	NetDuration initialRto = std::chrono::milliseconds(200);
};

/**
 * @class AdaptiveCongestion
 * @brief AIMD send-rate controller with RFC 6298 RTT/RTO estimation per peer.
 *
 * Each peer maintains an independent token bucket whose refill rate grows additively on
 * low-RTT acknowledgements and backs off multiplicatively on packet loss or severe RTT
 * inflation. Retransmission timeouts follow the RFC 6298 `srtt + 4 * rttvar` estimator
 * clamped to `[minRto, maxRto]`, with `1.5x` backoff on loss.
 */
class AdaptiveCongestion final : public CongestionController {
public:
	/**
	 * @brief Creates an adaptive controller using sanitized @p config bounds.
	 * @param config Tuning parameters.
	 */
	explicit AdaptiveCongestion(AdaptiveCongestionConfig config = {})
		: config_(sanitize(config)) {}

	/**
	 * @brief Checks whether the peer's token bucket holds at least @p bytes.
	 * @param peer Destination peer.
	 * @param bytes Datagram size including headers.
	 * @param now Current session time.
	 * @return True when the send is allowed.
	 */
	[[nodiscard]] bool canSend(PeerId peer, std::size_t bytes, TimePoint now) override {
		PeerBucket& state = stateFor(peer, now);
		refill(state, now);
		return state.tokens >= static_cast<double>(bytes);
	}

	/**
	 * @brief Consumes tokens for a transmitted datagram.
	 * @param peer Destination peer.
	 * @param bytes Datagram size including headers.
	 * @param now Current session time.
	 */
	void onSent(PeerId peer, std::size_t bytes, TimePoint now) override {
		PeerBucket& state = stateFor(peer, now);
		refill(state, now);
		state.tokens = std::max(0.0, state.tokens - static_cast<double>(bytes));
	}

	/**
	 * @brief Updates the RFC 6298 RTT/RTO estimator and adjusts the send rate.
	 * @param peer Peer that acknowledged.
	 * @param bytes Acknowledged payload size.
	 * @param rtt Measured round-trip time.
	 */
	void onAcked(PeerId peer, std::size_t bytes, NetDuration rtt) override {
		(void)bytes;
		PeerBucket& state = stateForUnstamped(peer);
		if (rtt > NetDuration::zero()) {
			const double sampleNs = static_cast<double>(
				std::chrono::duration_cast<std::chrono::nanoseconds>(rtt).count());
			if (!state.hasRtt) {
				state.srttNs = sampleNs;
				state.rttvarNs = sampleNs * 0.5;
				state.hasRtt = true;
			} else {
				const double err = sampleNs >= state.srttNs
					? (sampleNs - state.srttNs) : (state.srttNs - sampleNs);
				state.rttvarNs = 0.75 * state.rttvarNs + 0.25 * err;
				state.srttNs = 0.875 * state.srttNs + 0.125 * sampleNs;
			}
			const auto rawRto = std::chrono::duration_cast<NetDuration>(
				std::chrono::duration<double, std::nano>(state.srttNs + 4.0 * state.rttvarNs));
			state.rto = std::clamp(rawRto, config_.minRto, config_.maxRto);
		}

		if (rtt <= config_.rttThreshold) {
			const std::size_t next = state.rateBytesPerSecond + config_.additiveIncreaseBytesPerSecond;
			state.rateBytesPerSecond = std::min(config_.maxBytesPerSecond, next);
		} else if (rtt > config_.rttThreshold * 2) {
			const auto reduced = static_cast<std::size_t>(
				static_cast<double>(state.rateBytesPerSecond) * 0.9);
			state.rateBytesPerSecond = std::max(config_.minBytesPerSecond, reduced);
		}
	}

	/**
	 * @brief Reduces the peer's send rate multiplicatively and backs off its RTO.
	 * @param peer Affected peer.
	 * @param bytes Lost payload size.
	 */
	void onLost(PeerId peer, std::size_t bytes) override {
		(void)bytes;
		PeerBucket& state = stateForUnstamped(peer);
		const auto reduced = static_cast<std::size_t>(
			static_cast<double>(state.rateBytesPerSecond) * config_.multiplicativeDecrease);
		state.rateBytesPerSecond = std::max(config_.minBytesPerSecond, reduced);
		const auto backedOff = std::chrono::duration_cast<NetDuration>(
			std::chrono::duration<double, std::nano>(
				static_cast<double>(
					std::chrono::duration_cast<std::chrono::nanoseconds>(state.rto).count()) * 1.5));
		state.rto = std::clamp(backedOff, config_.minRto, config_.maxRto);
	}

	/**
	 * @brief Returns the current adaptive retransmission timeout for @p peer.
	 * @param peer Peer to query.
	 * @return Clamped RTO; @ref AdaptiveCongestionConfig::initialRto for unseen peers.
	 */
	[[nodiscard]] NetDuration retransmissionTimeout(PeerId peer) const override {
		const auto it = peers_.find(peer);
		return it != peers_.end() ? it->second.rto : config_.initialRto;
	}

	/** @brief Clears all per-peer state. */
	void reset() override { peers_.clear(); }

	/**
	 * @brief Current target send rate for @p peer in bytes per second.
	 * @param peer Peer to query.
	 * @return Rate in bytes per second; @ref AdaptiveCongestionConfig::initialBytesPerSecond for unseen peers.
	 */
	[[nodiscard]] std::size_t currentRate(PeerId peer) const noexcept {
		const auto it = peers_.find(peer);
		return it != peers_.end() ? it->second.rateBytesPerSecond : config_.initialBytesPerSecond;
	}

	/**
	 * @brief Current smoothed RTT estimate for @p peer.
	 * @param peer Peer to query.
	 * @return Smoothed RTT, or zero when no sample has been recorded.
	 */
	[[nodiscard]] NetDuration smoothedRtt(PeerId peer) const noexcept {
		const auto it = peers_.find(peer);
		if (it == peers_.end() || !it->second.hasRtt) return NetDuration::zero();
		return std::chrono::duration_cast<NetDuration>(
			std::chrono::duration<double, std::nano>(it->second.srttNs));
	}

	/**
	 * @brief Current RTT variance estimate for @p peer.
	 * @param peer Peer to query.
	 * @return RTT variance, or zero when no sample has been recorded.
	 */
	[[nodiscard]] NetDuration rttVariance(PeerId peer) const noexcept {
		const auto it = peers_.find(peer);
		if (it == peers_.end() || !it->second.hasRtt) return NetDuration::zero();
		return std::chrono::duration_cast<NetDuration>(
			std::chrono::duration<double, std::nano>(it->second.rttvarNs));
	}

	/** @brief Returns the active sanitized configuration. */
	[[nodiscard]] const AdaptiveCongestionConfig& config() const noexcept { return config_; }

private:
	struct PeerBucket {
		double tokens = 0.0;
		TimePoint updated {};
		bool initialized = false;
		std::size_t rateBytesPerSecond = 0;
		bool hasRtt = false;
		double srttNs = 0.0;
		double rttvarNs = 0.0;
		NetDuration rto {};
	};

	static AdaptiveCongestionConfig sanitize(AdaptiveCongestionConfig c) noexcept {
		c.minBytesPerSecond = std::max<std::size_t>(c.minBytesPerSecond, 1);
		c.maxBytesPerSecond = std::max(c.maxBytesPerSecond, c.minBytesPerSecond);
		c.initialBytesPerSecond = std::clamp(c.initialBytesPerSecond, c.minBytesPerSecond, c.maxBytesPerSecond);
		c.additiveIncreaseBytesPerSecond = std::max<std::size_t>(c.additiveIncreaseBytesPerSecond, 1);
		c.multiplicativeDecrease = std::clamp(c.multiplicativeDecrease, 0.1, 0.99);
		if (c.rttThreshold <= NetDuration::zero()) c.rttThreshold = std::chrono::milliseconds(150);
		if (c.minRto <= NetDuration::zero()) c.minRto = std::chrono::milliseconds(50);
		if (c.maxRto < c.minRto) c.maxRto = c.minRto;
		c.initialRto = std::clamp(c.initialRto, c.minRto, c.maxRto);
		return c;
	}

	static std::size_t burstFor(std::size_t rate) noexcept {
		return std::max<std::size_t>(rate / 4, 1500);
	}

	PeerBucket& stateForUnstamped(PeerId peer) {
		auto [it, inserted] = peers_.try_emplace(peer);
		if (inserted) {
			it->second.rateBytesPerSecond = config_.initialBytesPerSecond;
			it->second.tokens = static_cast<double>(burstFor(config_.initialBytesPerSecond));
			it->second.rto = config_.initialRto;
		}
		return it->second;
	}

	PeerBucket& stateFor(PeerId peer, TimePoint now) {
		PeerBucket& state = stateForUnstamped(peer);
		if (!state.initialized) {
			state.updated = now;
			state.initialized = true;
		}
		return state;
	}

	void refill(PeerBucket& state, TimePoint now) const noexcept {
		if (!state.initialized) {
			state.updated = now;
			state.initialized = true;
			return;
		}
		if (now <= state.updated) return;
		const double seconds = std::chrono::duration<double>(now - state.updated).count();
		const double cap = static_cast<double>(burstFor(state.rateBytesPerSecond));
		state.tokens = std::min(cap, state.tokens + seconds * static_cast<double>(state.rateBytesPerSecond));
		state.updated = now;
	}

	AdaptiveCongestionConfig config_;
	std::unordered_map<PeerId, PeerBucket> peers_;
};

} // namespace Net
} // namespace Elv

#endif // ELVNETCONGESTION_HPP

