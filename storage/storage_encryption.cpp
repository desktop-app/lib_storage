// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "storage/storage_encryption.h"

#include "base/openssl_help.h"

namespace Storage {
namespace {

constexpr auto kProviderCtrMin = size_type(4096);
constexpr auto kProviderCtrChunk = std::size_t(16 * 1024);

[[nodiscard]] std::size_t ProcessCtrBlocks(
		uchar *data,
		std::size_t size,
		const uchar *key,
		const uchar *iv) {
	const auto context = EVP_CIPHER_CTX_new();
	const auto buffer = static_cast<uchar*>(std::malloc(kProviderCtrChunk));
	const auto guard = gsl::finally([&] {
		EVP_CIPHER_CTX_free(context);
		std::free(buffer);
	});
	if (!context
		|| !buffer
		|| (EVP_EncryptInit_ex(
			context,
			EVP_aes_256_ctr(),
			nullptr,
			key,
			iv) != 1)) {
		return 0;
	}
	auto done = std::size_t(0);
	while (done != size) {
		const auto part = std::min(size - done, kProviderCtrChunk);
		auto written = 0;
		if ((EVP_EncryptUpdate(
				context,
				buffer,
				&written,
				data + done,
				int(part)) != 1)
			|| (written != int(part))) {
			break;
		}
		memcpy(data + done, buffer, part);
		done += part;
	}
	return done;
}

} // namespace

CtrState::CtrState(bytes::const_span key, bytes::const_span iv) {
	Expects(key.size() == _key.size());
	Expects(iv.size() == _iv.size());

	bytes::copy(_key, key);
	bytes::copy(_iv, iv);
}

template <typename Method>
void CtrState::process(bytes::span data, int64 offset, Method method) {
	Expects((data.size() % kBlockSize) == 0);
	Expects((offset % kBlockSize) == 0);

	const auto key = reinterpret_cast<const uchar*>(_key.data());
	const auto buffer = reinterpret_cast<uchar*>(data.data());
	const auto size = std::size_t(data.size());
	const auto blockIndex = offset / kBlockSize;
	auto done = std::size_t(0);
	if (data.size() >= kProviderCtrMin) {
		const auto start = incrementedIv(blockIndex);
		done = ProcessCtrBlocks(
			buffer,
			size,
			key,
			reinterpret_cast<const uchar*>(start.data()));
		if (done == size) {
			return;
		}
	}

	AES_KEY aes;
	AES_set_encrypt_key(key, _key.size() * CHAR_BIT, &aes);

	unsigned char ecountBuf[kBlockSize] = { 0 };
	unsigned int offsetInBlock = 0;
	auto iv = incrementedIv(blockIndex + int64(done / kBlockSize));

	CRYPTO_ctr128_encrypt(
		buffer + done,
		buffer + done,
		size - done,
		&aes,
		reinterpret_cast<unsigned char*>(iv.data()),
		ecountBuf,
		&offsetInBlock,
		(block128_f)method);
}

auto CtrState::incrementedIv(int64 blockIndex)
-> bytes::array<kIvSize> {
	Expects(blockIndex >= 0);

	if (!blockIndex) {
		return _iv;
	}
	auto result = _iv;
	auto digits = kIvSize;
	auto increment = uint64(blockIndex);
	do {
		--digits;
		increment += static_cast<uint64>(result[digits]);
		result[digits] = static_cast<bytes::type>(increment & 0xFFULL);
		increment >>= 8;
	} while (digits != 0 && increment != 0);
	return result;
}

void CtrState::encrypt(bytes::span data, int64 offset) {
	return process(data, offset, AES_encrypt);
}

void CtrState::decrypt(bytes::span data, int64 offset) {
	return process(data, offset, AES_encrypt);
}

EncryptionKey::EncryptionKey(bytes::vector &&data)
: _data(std::move(data)) {
	Expects(_data.size() == kSize || _data.size() == kSize_v2);
}

bool EncryptionKey::empty() const {
	return _data.empty();
}

EncryptionKey::operator bool() const {
	return !empty();
}

const bytes::vector &EncryptionKey::data() const {
	return _data;
}

CtrState EncryptionKey::prepareCtrState(bytes::const_span salt) const {
	Expects(salt.size() == kSaltSize);
	Expects(!empty());

	const auto data = bytes::make_span(_data);
	const auto key = openssl::Sha256(
		data.subspan(0, data.size() / 2),
		salt.subspan(0, kSaltSize / 2));
	const auto iv = openssl::Sha256(
		data.subspan(data.size() / 2),
		salt.subspan(kSaltSize / 2));

	return CtrState(
		key,
		bytes::make_span(iv).subspan(0, CtrState::kIvSize));
}

} // namespace Storage
