#include "EuphRandomDevice.hpp"
#include <stdexcept>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#endif
namespace Euph {
namespace Io {

RandomDevice::RandomDevice(RandomSource source) : source(source)
#ifndef _WIN32
  , randomFile_(fopen((source == RandomSource::RANDOM)? "/dev/random" : "/dev/urandom", "rb"),fclose)
#endif
{
#ifdef _WIN32
	// BCryptGenRandom with BCRYPT_USE_SYSTEM_PREFERRED_RNG needs no explicit provider handle.
	valid_ = true;
#endif
}

RandomDevice::~RandomDevice() = default;

RandomDevice::RandomDevice(RandomDevice&& mov) : source(mov.source)
#ifdef _WIN32
	, valid_(mov.valid_)
#else
	, randomFile_(std::move(mov.randomFile_))
#endif
{
#ifdef _WIN32
	mov.valid_ = false;
#endif
}

RandomDevice& RandomDevice::operator=(RandomDevice&& mov)
{
#ifdef _WIN32
	this->valid_ = mov.valid_;
	mov.valid_ = false;
#else
	this->randomFile_ = std::move(mov.randomFile_);
#endif
	this->source = mov.source;
	return *this;
}

size_t RandomDevice::read(void* buffer, size_t size, size_t count)
{
#ifdef _WIN32
	const size_t totalBytes = size * count;
	if (!valid_ || buffer == nullptr || totalBytes == 0) {
		return 0;
	}
	return BCryptGenRandom(nullptr, static_cast<PUCHAR>(buffer),
		static_cast<ULONG>(totalBytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0
		? count
		: 0;
#else
	return fread(buffer, size, count, randomFile_.get());
#endif
}

size_t RandomDevice::write(const void* buffer, size_t size, size_t count)
{
	(void)buffer;
	(void)size;
	(void)count;
	return 0;
}

int RandomDevice::seek(long offset, Elv::Io::SeekOrigin whence)
{
	(void)offset;
	(void)whence;
	return -1;
}

long RandomDevice::tell()
{
	return 0;
}

size_t RandomDevice::size()
{
	return 0;
}

bool RandomDevice::eof()
{
	return false;
}

Elv::Io::Mode RandomDevice::getMode() const
{
	return Elv::Io::Mode::READ;
}

bool RandomDevice::flush()
{
	return true;
}

bool RandomDevice::isValid() const
{
#ifdef _WIN32
	return valid_;
#else
	return randomFile_ != nullptr;
#endif
}

}
}
