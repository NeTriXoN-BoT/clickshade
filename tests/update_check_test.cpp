// Headless checks of the update notice's decisions. No request is made.
#include "update_check.h"

#include <cstdio>
#include <string>

namespace {
int passed = 0, failed = 0;
void Check(bool condition, const char* label) {
    std::printf("%s %s\n", condition ? "PASS" : "FAIL", label);
    condition ? ++passed : ++failed;
}
bool Reads(const wchar_t* text, const wchar_t* expected) {
    clickshade::VersionNumber version{};
    return clickshade::ParseVersion(text, version) && clickshade::VersionText(version) == expected;
}
bool Refuses(const wchar_t* text) {
    clickshade::VersionNumber version{};
    return !clickshade::ParseVersion(text, version);
}
} // namespace

int wmain() {
    using namespace clickshade;
    Check(Reads(L"v1.2", L"1.2") && Reads(L"1.2", L"1.2") && Reads(L"V10.34", L"10.34"), "release tags and plain versions parse");
    Check(Reads(L"v1.2.3", L"1.2.3") && Reads(L"1.2.0", L"1.2"), "a third number is shown only when it is used");
    Check(Refuses(L"") && Refuses(L"v") && Refuses(L"1") && Refuses(L"1.") && Refuses(L".1") && Refuses(L"1..2") &&
          Refuses(L"1.2.3.4") && Refuses(L"1.2-beta") && Refuses(L"1.2 ") && Refuses(L"latest") && Refuses(L"1.123456") &&
          Refuses(L"vv1.2") && Refuses(L"-1.2"), "anything but numbers is refused");
    Check(IsNewerVersion(L"1.3", L"1.2") && IsNewerVersion(L"1.10", L"1.9") && IsNewerVersion(L"2.0", L"1.99") &&
          IsNewerVersion(L"1.2.1", L"1.2"), "newer versions compare by number, not by letter");
    Check(!IsNewerVersion(L"1.2", L"1.2") && !IsNewerVersion(L"1.1", L"1.2") && !IsNewerVersion(L"1.2.0", L"1.2") &&
          !IsNewerVersion(L"", L"1.2") && !IsNewerVersion(L"oops", L"1.2"), "the same, an older or an unreadable version is not newer");

    Check(ReleaseTag(R"({"url":"https://x/1","tag_name":"v1.3","name":"ClickShade 1.3"})") == "v1.3", "the release tag is found");
    Check(ReleaseTag("{ \"id\" : 5 ,\r\n\t\"tag_name\" :\n \"v1.4\" }") == "v1.4", "spaces and line breaks do not matter");
    Check(ReleaseTag(R"({"body":"say \"tag_name\":\"v9.9\" twice","tag_name":"v1.3"})") == "v1.3", "release notes cannot pose as the tag");
    Check(ReleaseTag(R"({"author":{"tag_name":"v9.9"},"assets":[{"tag_name":"v8.8"}],"tag_name":"v1.3"})") == "v1.3",
          "nested objects are skipped");
    Check(ReleaseTag(R"({"name":"tag_name","tag_name":"v1.3"})") == "v1.3", "a value that reads tag_name is not the name");
    Check(ReleaseTag(R"({"message":"Not Found"})").empty() && ReleaseTag("").empty() && ReleaseTag("<html>").empty() &&
          ReleaseTag(R"({"tag_name":null})").empty() && ReleaseTag(R"({"tag_name":"v1.3)").empty() &&
          ReleaseTag(R"({"tag_name":"v1.3\)").empty() && ReleaseTag(R"(["tag_name","v1.3"])").empty(),
          "errors, cut-off and unexpected answers give no tag");

    constexpr unsigned day = 24u * 60u * 60u;
    Check(UpdateCheckDue(0, 1800000000u) && UpdateCheckDue(1800000000u, 1800000000u + day), "a check is due at first and after a day");
    Check(!UpdateCheckDue(1800000000u, 1800000000u) && !UpdateCheckDue(1800000000u, 1800000000u + day - 1), "and not before");
    Check(UpdateCheckDue(1800000000u, 1700000000u), "a clock that was set back does not stop the checks");
    std::printf("RESULT %d passed, %d failed; no network access.\n", passed, failed);
    return failed ? 1 : 0;
}
