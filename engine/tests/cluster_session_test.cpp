// One client's DX-cluster session (cluster_session.hpp), bytes in and out: the login, telnet's commands taken out, the commands
// logging programs send, and the spot lines.
#include "kz4ap/cluster_session.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace kz4ap::spots;

namespace {

constexpr std::int64_t kNoon = 1795869240000;  // 2026-11-28 12:34:00 UTC, ms since 1970

Spot spot(std::string call, double freq_hz, std::int64_t at_ms = kNoon) {
    Spot s;
    s.call = std::move(call);
    s.freq_hz = freq_hz;
    s.snr_db = 12;
    s.wpm = 25;
    s.tag = Tag::Cq;
    s.time_unix_ms = at_ms;
    return s;
}

std::vector<std::string> lines_of(const std::string& out) {
    std::vector<std::string> lines;
    std::size_t at = 0;
    for (std::size_t end; (end = out.find("\r\n", at)) != std::string::npos; at = end + 2) lines.push_back(out.substr(at, end - at));
    if (at < out.size()) lines.push_back(out.substr(at));
    return lines;
}

}  // namespace

TEST(ClusterSession, AsksForACallThenLogsIn) {
    ClusterSession s("N0CALL", "0.1.0");
    EXPECT_TRUE(s.greeting().ends_with("Please enter your call: "));
    EXPECT_EQ(s.spot_line(spot("K1ABC", 7025000.0)), "");  // nothing before the login
    const std::string out = s.receive("w1xyz-2\r\n", {}, kNoon);
    EXPECT_TRUE(s.logged_in());
    EXPECT_EQ(s.user(), "W1XYZ-2");
    const std::vector<std::string> lines = lines_of(out);
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_EQ(lines[0], "Hello W1XYZ-2, this is N0CALL-#. Type help for the commands.");
    EXPECT_EQ(lines[1], "W1XYZ-2 de N0CALL-# 28-Nov-2026 1234Z >");
    EXPECT_EQ(s.spot_line(spot("K1ABC", 7025000.0)), "DX de N0CALL-#:   7025.0  K1ABC          12 dB  25 WPM  CQ            1234Z\r\n");
}

TEST(ClusterSession, ATelnetCommandSplitAcrossReadsIsStillRemoved) {
    // IAC SB NAWS 0 80 0 24 IAC SE, then IAC DO ECHO, cut at every byte: none of it reaches the call.
    const std::string bytes = std::string("\xff\xfa\x1f\x00\x50\x00\x18\xff\xf0\xff\xfd\x01", 12) + "W1XYZ\r\n";
    for (std::size_t cut = 1; cut < 12; ++cut) {
        ClusterSession s("N0CALL", "0.1.0");
        s.receive(bytes.substr(0, cut), {}, kNoon);
        s.receive(bytes.substr(cut), {}, kNoon);
        EXPECT_TRUE(s.logged_in()) << cut;
        EXPECT_EQ(s.user(), "W1XYZ") << cut;
    }
}

TEST(ClusterSession, ReceiveLineAnswersOneLineAtATime) {
    ClusterSession s("N0CALL", "0.1.0");
    std::vector<Spot> recent(100, spot("K1ABC", 7025000.0));
    std::size_t consumed = 0;
    const std::string input = "W1XYZ\r\nsh/dx 100\r\nsh/dx 100\r\n";
    EXPECT_NE(s.receive_line(input, recent, kNoon, consumed).find("Hello W1XYZ"), std::string::npos);
    EXPECT_EQ(consumed, 6u);  // the line ends at its CR; the LF after it goes with the next line
    std::string_view rest = std::string_view(input).substr(consumed);
    const std::string one = s.receive_line(rest, recent, kNoon, consumed);
    EXPECT_EQ(consumed, 11u);  // the LF, then "sh/dx 100" and its CR
    EXPECT_EQ(lines_of(one).size(), 101u);  // 100 spots and the prompt: about 7.8 kB, the most one line can ask for
    EXPECT_LT(one.size(), 8000u);
    // No line end: everything taken, nothing answered.
    EXPECT_EQ(s.receive_line("sh/d", recent, kNoon, consumed), "");
    EXPECT_EQ(consumed, 4u);
}

TEST(ClusterSession, TakesTheLoginInPiecesAndAnyLineEnd) {
    for (const std::string& end : {std::string("\r\n"), std::string("\n"), std::string("\r"), std::string("\r\0", 2)}) {
        ClusterSession s("N0CALL", "0.1.0");
        EXPECT_EQ(s.receive("W1", {}, kNoon), "");
        EXPECT_EQ(s.receive("XYZ", {}, kNoon), "");
        const std::string out = s.receive(end, {}, kNoon);
        EXPECT_TRUE(s.logged_in()) << end.size();
        EXPECT_EQ(s.user(), "W1XYZ");
        // An LF right after a CR is the same line end; after any other end it is an empty line, answered with a prompt.
        EXPECT_EQ(lines_of(out + s.receive("\n", {}, kNoon)).size(), end == "\r" ? 2u : 3u) << end.size();
    }
}

TEST(ClusterSession, StripsTelnetsCommandsAndBackspaces) {
    ClusterSession s("N0CALL", "0.1.0");
    // IAC DO ECHO, IAC WILL NAWS, a subnegotiation (IAC SB NAWS 0 80 0 24 IAC SE), a mistyped letter rubbed out.
    const std::string bytes = std::string("\xff\xfd\x01\xff\xfb\x1f\xff\xfa\x1f\x00\x50\x00\x18\xff\xf0", 15) + "W1XYQ\bZ\r\n";
    s.receive(bytes, {}, kNoon);
    EXPECT_TRUE(s.logged_in());
    EXPECT_EQ(s.user(), "W1XYZ");
}

TEST(ClusterSession, RefusesWhatIsNotACallAndGivesUpAfterFiveTries) {
    ClusterSession s("N0CALL", "0.1.0");
    EXPECT_EQ(s.receive("\r\n", {}, kNoon), "");  // an empty line: nothing
    for (int i = 1; i < ClusterSession::kMaxLoginTries; ++i) {
        const std::string out = s.receive(i % 2 ? "hello\r\n" : "K1$X\r\n", {}, kNoon);
        EXPECT_FALSE(s.logged_in());
        EXPECT_FALSE(s.closing());
        EXPECT_TRUE(out.ends_with("Please enter your call: ")) << out;
    }
    s.receive("nocall\r\n", {}, kNoon);
    EXPECT_FALSE(s.logged_in());
    EXPECT_TRUE(s.closing());
}

TEST(ClusterSession, ShowDxSendsTheLatestSpotsOldestFirst) {
    ClusterSession s("N0CALL", "0.1.0");
    s.receive("W1XYZ\r\n", {}, kNoon);
    std::vector<Spot> recent;
    for (int i = 0; i < 15; ++i) recent.push_back(spot(i % 2 ? "K1ABC" : "DL1XY", 7020000.0 + 1000.0 * i, kNoon + 60000LL * i));
    // sh/dx: 10, the latest last.
    std::vector<std::string> lines = lines_of(s.receive("sh/dx\r\n", recent, kNoon));
    ASSERT_EQ(lines.size(), 11u);
    EXPECT_TRUE(lines[0].starts_with("DX de N0CALL-#:   7025.0  K1ABC")) << lines[0];
    EXPECT_TRUE(lines[9].starts_with("DX de N0CALL-#:   7034.0  DL1XY")) << lines[9];
    EXPECT_TRUE(lines[10].starts_with("W1XYZ de N0CALL-#")) << lines[10];
    // The forms logging programs send: a number, a slash or a space, upper case, a call's start.
    EXPECT_EQ(lines_of(s.receive("SH/DX 3\r\n", recent, kNoon)).size(), 4u);
    EXPECT_EQ(lines_of(s.receive("show/dx/30\r\n", recent, kNoon)).size(), 16u);
    EXPECT_EQ(lines_of(s.receive("sh dx 2\r\n", recent, kNoon)).size(), 3u);
    lines = lines_of(s.receive("sh/dx k1 20\r\n", recent, kNoon));
    ASSERT_EQ(lines.size(), 8u);
    for (std::size_t i = 0; i + 1 < lines.size(); ++i) EXPECT_NE(lines[i].find("K1ABC"), std::string::npos) << lines[i];
    lines = lines_of(s.receive("sh/dx\r\n", {}, kNoon));
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_EQ(lines[0], "No spots yet.");
}

TEST(ClusterSession, AnswersOtherCommandsHarmlessly) {
    ClusterSession s("N0CALL", "0.1.0");
    s.receive("W1XYZ\r\n", {}, kNoon);
    for (const char* command : {"set/skimmer", "SET/NOBEACON", "set/raw", "unset/echo", "set/name Joe", "accept/spots by_zone 5",
                                "set/dx/filter", "sh/version", "help", "", "sh/wwv", "xyzzy"}) {
        const std::vector<std::string> lines = lines_of(s.receive(std::string(command) + "\r\n", {}, kNoon));
        ASSERT_FALSE(lines.empty()) << command;
        EXPECT_TRUE(lines.back().starts_with("W1XYZ de N0CALL-# ")) << command;  // the prompt after each
        EXPECT_FALSE(s.closing()) << command;
        EXPECT_TRUE(s.logged_in()) << command;
    }
    EXPECT_NE(s.receive("sh/version\r\n", {}, kNoon).find("KZ4AP Skimmer 0.1.0"), std::string::npos);
    EXPECT_NE(s.receive("xyzzy\r\n", {}, kNoon).find("Unknown command: xyzzy"), std::string::npos);
    EXPECT_FALSE(s.spot_line(spot("K1ABC", 7025000.0)).empty());
}

TEST(ClusterSession, NoSkimmerStopsTheSpotsAndSkimmerStartsThem) {
    ClusterSession s("N0CALL", "0.1.0");
    s.receive("W1XYZ\r\n", {}, kNoon);
    s.receive("set/noskimmer\r\n", {}, kNoon);
    EXPECT_EQ(s.spot_line(spot("K1ABC", 7025000.0)), "");
    s.receive("set/skimmer\r\n", {}, kNoon);
    EXPECT_FALSE(s.spot_line(spot("K1ABC", 7025000.0)).empty());
    s.receive("unset/skimmer\r\n", {}, kNoon);
    EXPECT_EQ(s.spot_line(spot("K1ABC", 7025000.0)), "");
}

TEST(ClusterSession, ByeSaysGoodbyeAndIgnoresTheRest) {
    for (const char* command : {"bye", "QUIT", "q", "exit", "logout"}) {
        ClusterSession s("N0CALL", "0.1.0");
        s.receive("W1XYZ\r\n", {}, kNoon);
        const std::string out = s.receive(std::string(command) + "\r\nsh/dx\r\n", {}, kNoon);
        EXPECT_EQ(out, "73 de N0CALL-#\r\n") << command;
        EXPECT_TRUE(s.closing()) << command;
        EXPECT_EQ(s.spot_line(spot("K1ABC", 7025000.0)), "");
    }
}

TEST(ClusterSession, ALongLineIsCutAndControlBytesDropped) {
    ClusterSession s("N0CALL", "0.1.0");
    s.receive("W1XYZ\r\n", {}, kNoon);
    const std::string out = s.receive("xy" + std::string(10000, 'z') + "\x01\x1b\r\n", {}, kNoon);
    EXPECT_LT(out.size(), ClusterSession::kMaxLineChars + 200);
    EXPECT_NE(out.find("Unknown command: xyzz"), std::string::npos);
}
