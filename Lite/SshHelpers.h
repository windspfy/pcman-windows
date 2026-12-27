#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace SshHelpers {

inline std::string ResolveUsername(const std::string& explicitUser, unsigned int codePage)
{
	if (!explicitUser.empty())
		return explicitUser;
	return codePage == 65001u ? "bbsu" : "bbs";
}

inline std::string NormalizeTermType(const std::string& termType)
{
	return termType.empty() ? "xterm" : termType;
}

inline std::string NormalizeHostPort(const std::string& host, unsigned short port)
{
	std::string lower = host;
	for (char& ch : lower) {
		if (ch >= 'A' && ch <= 'Z')
			ch = static_cast<char>(ch - 'A' + 'a');
	}
	if (!lower.empty() && lower.back() == '.')
		lower.pop_back();

	const bool isIpv6 = lower.find(':') != std::string::npos &&
		(lower.empty() || lower.front() != '[');
	std::string result;
	if (isIpv6) {
		result = "[" + lower + "]:" + std::to_string(port);
	} else {
		result = lower + ":" + std::to_string(port);
	}
	return result;
}

inline std::string FormatSha256Fingerprint(const unsigned char* digest, size_t len)
{
	static const char kBase64[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	if (!digest || len == 0)
		return std::string();

	std::string encoded = "SHA256:";
	encoded.reserve(7 + ((len + 2) / 3) * 4);

	size_t i = 0;
	while (i + 3 <= len) {
		const uint32_t triple =
			(static_cast<uint32_t>(digest[i]) << 16) |
			(static_cast<uint32_t>(digest[i + 1]) << 8) |
			static_cast<uint32_t>(digest[i + 2]);
		encoded.push_back(kBase64[(triple >> 18) & 0x3F]);
		encoded.push_back(kBase64[(triple >> 12) & 0x3F]);
		encoded.push_back(kBase64[(triple >> 6) & 0x3F]);
		encoded.push_back(kBase64[triple & 0x3F]);
		i += 3;
	}

	const size_t rem = len - i;
	if (rem == 1) {
		const uint32_t v = static_cast<uint32_t>(digest[i]) << 16;
		encoded.push_back(kBase64[(v >> 18) & 0x3F]);
		encoded.push_back(kBase64[(v >> 12) & 0x3F]);
	} else if (rem == 2) {
		const uint32_t v =
			(static_cast<uint32_t>(digest[i]) << 16) |
			(static_cast<uint32_t>(digest[i + 1]) << 8);
		encoded.push_back(kBase64[(v >> 18) & 0x3F]);
		encoded.push_back(kBase64[(v >> 12) & 0x3F]);
		encoded.push_back(kBase64[(v >> 6) & 0x3F]);
	}
	return encoded;
}

enum class HostKeyCheckResult {
	Match = 0,
	NotFound = 1,
	Mismatch = 2,
};

struct KnownHostEntry {
	std::string hostPort;
	std::string keyType;
	std::string fingerprint;
};

class KnownHostsStore {
public:
	void Parse(const std::string& content)
	{
		entries_.clear();
		std::istringstream iss(content);
		std::string line;
		while (std::getline(iss, line)) {
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			const size_t first = line.find_first_not_of(" \t");
			if (first == std::string::npos || line[first] == '#')
				continue;

			std::istringstream ls(line.substr(first));
			KnownHostEntry entry;
			if (ls >> entry.hostPort >> entry.keyType >> entry.fingerprint) {
				entries_.push_back(std::move(entry));
			}
		}
	}

	HostKeyCheckResult Check(
		const std::string& host,
		unsigned short port,
		const std::string& keyType,
		const std::string& fingerprint,
		std::string* expectedFingerprint = nullptr) const
	{
		const std::string target = NormalizeHostPort(host, port);
		for (const auto& entry : entries_) {
			if (entry.hostPort == target && entry.keyType == keyType) {
				if (entry.fingerprint == fingerprint)
					return HostKeyCheckResult::Match;
				if (expectedFingerprint)
					*expectedFingerprint = entry.fingerprint;
				return HostKeyCheckResult::Mismatch;
			}
		}
		return HostKeyCheckResult::NotFound;
	}

	void Upsert(
		const std::string& host,
		unsigned short port,
		const std::string& keyType,
		const std::string& fingerprint)
	{
		const std::string target = NormalizeHostPort(host, port);
		for (auto& entry : entries_) {
			if (entry.hostPort == target && entry.keyType == keyType) {
				entry.fingerprint = fingerprint;
				return;
			}
		}
		entries_.push_back(KnownHostEntry{ target, keyType, fingerprint });
	}

	std::string Serialize() const
	{
		std::ostringstream oss;
		oss << "# PCMan SSH known hosts\n";
		for (const auto& entry : entries_) {
			oss << entry.hostPort << ' ' << entry.keyType << ' ' << entry.fingerprint << '\n';
		}
		return oss.str();
	}

	const std::vector<KnownHostEntry>& Entries() const { return entries_; }

private:
	std::vector<KnownHostEntry> entries_;
};

} // namespace SshHelpers
