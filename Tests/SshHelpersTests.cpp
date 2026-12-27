#include "../Lite/SshHelpers.h"

#include <cstdio>
#include <string>

namespace
{

int Check(bool condition, const char* name)
{
	if (!condition)
	{
		std::printf("FAIL SshHelpersTests: %s\n", name);
		return 1;
	}
	return 0;
}

} // namespace

int RunSshHelpersTests()
{
	int failures = 0;

	// ResolveUsername
	failures += Check(SshHelpers::ResolveUsername("bbs", 950u) == "bbs", "explicit_bbs");
	failures += Check(SshHelpers::ResolveUsername("bbsu", 950u) == "bbsu", "explicit_bbsu_overrides_cp");
	failures += Check(SshHelpers::ResolveUsername("", 950u) == "bbs", "default_big5_to_bbs");
	failures += Check(SshHelpers::ResolveUsername("", 65001u) == "bbsu", "default_utf8_to_bbsu");

	// NormalizeTermType
	failures += Check(SshHelpers::NormalizeTermType("") == "xterm", "default_term_xterm");
	failures += Check(SshHelpers::NormalizeTermType("vt100") == "vt100", "preserve_term");

	// NormalizeHostPort
	failures += Check(SshHelpers::NormalizeHostPort("PTT.CC", 22) == "ptt.cc:22", "lowercase_host");
	failures += Check(SshHelpers::NormalizeHostPort("ptt.cc.", 22) == "ptt.cc:22", "strip_trailing_dot");
	failures += Check(SshHelpers::NormalizeHostPort("2001:db8::1", 22) == "[2001:db8::1]:22", "bracket_ipv6");

	// FormatSha256Fingerprint (32 zero bytes -> SHA256:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA)
	const unsigned char zeroDigest[32] = {};
	failures += Check(
		SshHelpers::FormatSha256Fingerprint(zeroDigest, sizeof(zeroDigest)) ==
			"SHA256:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
		"sha256_zero_base64");
	failures += Check(
		SshHelpers::FormatSha256Fingerprint(nullptr, 0).empty(),
		"sha256_empty");

	// KnownHostsStore: parse, check, upsert, serialize
	SshHelpers::KnownHostsStore store;
	store.Parse(
		"# comment\r\n"
		"\n"
		"ptt.cc:22 ssh-rsa SHA256:abc123\r\n"
		"ptt2.cc:22 ecdsa-sha2-nistp256 SHA256:def456\n");

	std::string expected;
	failures += Check(
		store.Check("PTT.CC", 22, "ssh-rsa", "SHA256:abc123") == SshHelpers::HostKeyCheckResult::Match,
		"known_hosts_match");
	failures += Check(
		store.Check("ptt.cc", 22, "ssh-ed25519", "SHA256:xyz") == SshHelpers::HostKeyCheckResult::NotFound,
		"known_hosts_different_key_type_not_found");
	failures += Check(
		store.Check("ptt.cc", 2222, "ssh-rsa", "SHA256:abc123") == SshHelpers::HostKeyCheckResult::NotFound,
		"known_hosts_different_port_not_found");
	failures += Check(
		store.Check("ptt.cc", 22, "ssh-rsa", "SHA256:changed", &expected) == SshHelpers::HostKeyCheckResult::Mismatch &&
			expected == "SHA256:abc123",
		"known_hosts_mismatch_reports_expected");

	store.Upsert("ptt.cc", 22, "ssh-rsa", "SHA256:updated");
	store.Upsert("ptt.cc", 22, "ssh-ed25519", "SHA256:newkey");

	SshHelpers::KnownHostsStore reloaded;
	reloaded.Parse(store.Serialize());
	failures += Check(reloaded.Entries().size() == 3, "known_hosts_roundtrip_count");
	failures += Check(
		reloaded.Check("ptt.cc", 22, "ssh-rsa", "SHA256:updated") == SshHelpers::HostKeyCheckResult::Match,
		"known_hosts_updated_persists");
	failures += Check(
		reloaded.Check("ptt.cc", 22, "ssh-ed25519", "SHA256:newkey") == SshHelpers::HostKeyCheckResult::Match,
		"known_hosts_inserted_persists");

	if (failures == 0)
		std::printf("SshHelpersTests: PASS\n");
	return failures;
}
