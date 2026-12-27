// Join and reply codes: one side's WebRTC session description as text a player can paste (Discord,
// a chat). The host's description is the join code, the guest's answer the reply code.
//
// The code holds the player's network addresses (local and, with STUN, public): it is meant for the
// one friend who joins, like an invite link.
#pragma once

#include <optional>
#include <string>

namespace coop {

enum class CodeKind { kJoin, kReply };

// Compact form "SKJ3." / "SKR3." (H.264), "SKJ4." / "SKR4." (with H.265, 2026-12-14) + base64url of the layout number and the parts that change between
// sessions (ICE credentials, DTLS fingerprint, setup role, candidates); the rest of the SDP is one of
// this program's fixed layouts (kLayouts in codes.cpp). A description that fits none goes out whole
// as "SKJ1." / "SKR1.".
std::string EncodeCode(CodeKind kind, const std::string& sdp);

// The SDP inside a code of the given kind (either form); nullopt for anything else (wrong kind,
// damaged text). Spaces and line breaks a chat inserted are skipped.
std::optional<std::string> DecodeCode(CodeKind kind, const std::string& code);

// A code of either kind in a form this program doesn't know yet ("SKJ5." and up): the friend's add-on is newer.
bool IsNewerCode(const std::string& code);

}  // namespace coop
