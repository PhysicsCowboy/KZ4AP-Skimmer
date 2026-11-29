// One client of the DX-cluster telnet spot server, without its socket: the login exchange, the commands logging programs send, and
// the spot lines it is sent. Bytes in, bytes out; the app's TCP server (app/src/spot_server.hpp) carries them. Lines go out with
// CR LF, the telnet network virtual terminal's line end. docs/user-guide.md, "Spot server", lists what a client can send.
#pragma once

#include "kz4ap/spots.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace kz4ap::spots {

class ClusterSession {
public:
    // A line is kept to this many characters; the rest of a longer one is dropped (a client cannot grow the session's memory).
    static constexpr std::size_t kMaxLineChars = 256;
    // Logins refused (not a call) before the session closes.
    static constexpr int kMaxLoginTries = 5;
    // sh/dx sends this many spots when it names no number, and at most kMaxShowSpots (DXSpider's 10 by default; heuristic bound).
    static constexpr int kDefaultShowSpots = 10;
    static constexpr int kMaxShowSpots = 100;

    // node: the skimmer's call (normalized_call), shown as node-# as in its spots; version: the program's, for sh/version.
    ClusterSession(std::string node, std::string version);

    // What to send on connecting: a greeting and the login prompt (no line end after the prompt, as clusters send it).
    std::string greeting() const;
    // Bytes from the client, telnet's commands (IAC ...) taken out; returns what to send back. recent: the latest spots, oldest first,
    // for sh/dx; now_unix_ms: the clock, for the prompt.
    std::string receive(std::string_view bytes, std::span<const Spot> recent, std::int64_t now_unix_ms);
    // The same up to the first line that ends among these bytes, its answer only; consumed: the bytes taken (all of them when no line
    // ends). One line's answer is at most kMaxShowSpots spot lines and a prompt, about 8 kB, so a server that takes a line only while
    // its client's queue has room bounds what it holds (spot_server.hpp).
    std::string receive_line(std::string_view bytes, std::span<const Spot> recent, std::int64_t now_unix_ms, std::size_t& consumed);
    // The line for this spot with its line end, or empty while the client is not logged in or has asked for none (set/noskimmer).
    std::string spot_line(const Spot& spot) const;

    bool logged_in() const { return logged_in_; }
    // The client said bye, or failed to log in: close once what receive returned is sent.
    bool closing() const { return closing_; }
    const std::string& user() const { return user_; }
    void set_node(std::string node) { node_ = std::move(node); }

private:
    std::string line_done(std::string_view line, std::span<const Spot> recent, std::int64_t now_unix_ms);
    std::string command(std::string_view line, std::span<const Spot> recent, std::int64_t now_unix_ms);
    std::string prompt(std::int64_t now_unix_ms) const;

    std::string node_;
    std::string version_;
    std::string user_;
    bool logged_in_ = false;
    bool closing_ = false;
    bool spots_on_ = true;
    int login_tries_ = 0;
    std::string line_;
    // Telnet's commands in the stream (RFC 854): 0 none; 1 after IAC; 2 after IAC and an option verb, one byte to go; 3 inside a
    // subnegotiation; 4 after IAC inside one.
    int iac_ = 0;
    bool after_cr_ = false;  // the last byte ended a line with CR: an LF or NUL right after it is the same line end
};

}  // namespace kz4ap::spots
