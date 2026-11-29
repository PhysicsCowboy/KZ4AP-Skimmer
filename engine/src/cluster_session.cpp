#include "kz4ap/cluster_session.hpp"

#include "kz4ap/utc_time.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <utility>
#include <vector>

namespace kz4ap::spots {

namespace {

constexpr unsigned char kIac = 255, kSb = 250, kSe = 240, kWill = 251, kDont = 254;
constexpr std::string_view kCrLf = "\r\n";

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// The words of a command, split at spaces and slashes, in lower case: "SH/DX 20" and "sh dx/20" give sh, dx, 20.
std::vector<std::string> words_of(std::string_view line) {
    std::vector<std::string> out;
    std::string word;
    for (const char c : line) {
        if (c == ' ' || c == '/') {
            if (!word.empty()) out.push_back(lower(word));
            word.clear();
        } else {
            word.push_back(c);
        }
    }
    if (!word.empty()) out.push_back(lower(word));
    return out;
}

std::optional<int> number_of(const std::string& word) {
    int n = 0;
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), n);
    if (error != std::errc{} || end != word.data() + word.size()) return std::nullopt;
    return n;
}

// A login: a call as a logging program sends it, an SSID allowed (W1XYZ-2): letters, digits, '/' and '-', 3 to 20 of them, a letter
// and a digit among them. Upper case.
std::optional<std::string> login_call(std::string_view line) {
    std::string call;
    for (const char c : line) {
        if (c == ' ') break;
        const auto u = static_cast<unsigned char>(c);
        if (!std::isalnum(u) && c != '/' && c != '-') return std::nullopt;
        call.push_back(static_cast<char>(std::toupper(u)));
    }
    const bool letter = std::any_of(call.begin(), call.end(), [](char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; });
    const bool digit = std::any_of(call.begin(), call.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; });
    if (call.size() < 3 || call.size() > 20 || !letter || !digit) return std::nullopt;
    return call;
}

bool is_one_of(const std::string& word, std::initializer_list<std::string_view> names) {
    return std::find(names.begin(), names.end(), word) != names.end();
}

}  // namespace

ClusterSession::ClusterSession(std::string node, std::string version) : node_(std::move(node)), version_(std::move(version)) {}

std::string ClusterSession::greeting() const {
    return "Welcome to KZ4AP Skimmer's spot server, " + node_ + "-#: CW spots from one local skimmer.\r\nPlease enter your call: ";
}

std::string ClusterSession::prompt(std::int64_t now_unix_ms) const {
    static constexpr const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const CivilTime t = civil_from_unix_ms(now_unix_ms);
    char when[32];
    std::snprintf(when, sizeof when, "%02d-%s-%04d %02d%02dZ", t.day, kMonths[(t.month - 1) % 12], t.year, t.hour, t.minute);
    return user_ + " de " + node_ + "-# " + when + " >\r\n";
}

std::string ClusterSession::receive(std::string_view bytes, std::span<const Spot> recent, std::int64_t now_unix_ms) {
    std::string out;
    while (!bytes.empty() && !closing_) {
        std::size_t consumed = 0;
        out += receive_line(bytes, recent, now_unix_ms, consumed);
        bytes.remove_prefix(consumed);
    }
    return out;
}

std::string ClusterSession::receive_line(std::string_view bytes, std::span<const Spot> recent, std::int64_t now_unix_ms,
                                         std::size_t& consumed) {
    std::string out;
    consumed = 0;
    for (const char ch : bytes) {
        if (closing_) break;
        ++consumed;
        const auto b = static_cast<unsigned char>(ch);
        // Telnet's commands: IAC, then a verb; WILL, WONT, DO and DONT take one option byte; SB opens a subnegotiation that IAC SE
        // closes; IAC IAC is a data byte 255, which no command uses. None is answered: the client's defaults stand.
        switch (iac_) {
            case 1:
                iac_ = b == kSb ? 3 : (b >= kWill && b <= kDont) ? 2 : 0;
                continue;
            case 2: iac_ = 0; continue;
            case 3: iac_ = b == kIac ? 4 : 3; continue;
            case 4: iac_ = b == kSe ? 0 : 3; continue;
            default: break;
        }
        if (b == kIac) {
            iac_ = 1;
            continue;
        }
        const bool was_cr = after_cr_;
        after_cr_ = false;
        if (b == '\r' || b == '\n') {
            if (b == '\n' && was_cr) continue;  // CR LF: one line end
            after_cr_ = b == '\r';
            out += line_done(line_, recent, now_unix_ms);
            line_.clear();
            return out;  // one line at a time
        } else if (b == 0) {
            continue;  // CR NUL is a bare CR (RFC 854); a NUL elsewhere means nothing
        } else if (b == 8 || b == 127) {
            if (!line_.empty()) line_.pop_back();  // backspace, from a client sending each key
        } else if (b >= 32 && b < 127 && line_.size() < kMaxLineChars) {
            line_.push_back(ch);
        } else if (b == '\t' && line_.size() < kMaxLineChars) {
            line_.push_back(' ');
        }
    }
    return out;
}

std::string ClusterSession::line_done(std::string_view line, std::span<const Spot> recent, std::int64_t now_unix_ms) {
    while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
    while (!line.empty() && line.back() == ' ') line.remove_suffix(1);
    if (!logged_in_) {
        if (line.empty()) return {};
        if (const auto call = login_call(line)) {
            user_ = *call;
            logged_in_ = true;
            return "Hello " + user_ + ", this is " + node_ + "-#. Type help for the commands.\r\n" + prompt(now_unix_ms);
        }
        if (++login_tries_ >= kMaxLoginTries) {
            closing_ = true;
            return "Sorry, that is not a call. Goodbye.\r\n";
        }
        return "Sorry, that is not a call.\r\nPlease enter your call: ";
    }
    return command(line, recent, now_unix_ms);
}

std::string ClusterSession::command(std::string_view line, std::span<const Spot> recent, std::int64_t now_unix_ms) {
    const std::vector<std::string> w = words_of(line);
    std::string out;
    if (w.empty()) return prompt(now_unix_ms);
    const std::string& verb = w[0];
    const std::string object = w.size() > 1 ? w[1] : std::string();
    if (is_one_of(verb, {"bye", "b", "quit", "q", "exit", "logout", "logoff"})) {
        closing_ = true;
        return "73 de " + node_ + "-#\r\n";
    }
    if (is_one_of(verb, {"sh", "sho", "show"}) && is_one_of(object, {"dx", "fdx"})) {
        // sh/dx [n] [call]: the latest n spots (kDefaultShowSpots, at most kMaxShowSpots), of calls starting with `call` if given,
        // oldest first, as DX lines.
        int n = kDefaultShowSpots;
        std::string start;
        for (std::size_t i = 2; i < w.size(); ++i) {
            if (const auto k = number_of(w[i])) {
                n = std::clamp(*k, 1, kMaxShowSpots);
            } else {
                start = normalized_call(w[i]);
            }
        }
        std::vector<const Spot*> picked;
        for (auto it = recent.rbegin(); it != recent.rend() && static_cast<int>(picked.size()) < n; ++it)
            if (start.empty() || it->call.starts_with(start)) picked.push_back(&*it);
        if (picked.empty()) out += "No spots yet.\r\n";
        for (auto it = picked.rbegin(); it != picked.rend(); ++it) out += format_line(**it, node_) + std::string(kCrLf);
        return out + prompt(now_unix_ms);
    }
    if (is_one_of(verb, {"sh", "sho", "show"}) && is_one_of(object, {"version", "ver"}))
        return "KZ4AP Skimmer " + version_ + ", its spot server.\r\n" + prompt(now_unix_ms);
    if (verb == "set" && object == "skimmer") {
        spots_on_ = true;
        return "Skimmer spots on.\r\n" + prompt(now_unix_ms);
    }
    if ((verb == "set" && object == "noskimmer") || (verb == "unset" && object == "skimmer")) {
        spots_on_ = false;
        return "Skimmer spots off: set/skimmer turns them back on.\r\n" + prompt(now_unix_ms);
    }
    if (is_one_of(verb, {"set", "unset", "accept", "reject", "clear"}))
        return "Noted; this server has no settings or filters: it sends every CW spot of its skimmer.\r\n" + prompt(now_unix_ms);
    if (is_one_of(verb, {"help", "h", "?"}))
        return "Commands: sh/dx [n] [call] (the latest spots, 10 by default, at most 100), set/skimmer, set/noskimmer, sh/version, bye.\r\n" +
               prompt(now_unix_ms);
    return "Unknown command: " + std::string(line) + " (type help).\r\n" + prompt(now_unix_ms);
}

std::string ClusterSession::spot_line(const Spot& spot) const {
    if (!logged_in_ || !spots_on_ || closing_) return {};
    return format_line(spot, node_) + std::string(kCrLf);
}

}  // namespace kz4ap::spots
