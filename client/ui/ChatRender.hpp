#pragma once

#include "client/ui/ChatHistoryStore.hpp"

#include <QString>

namespace vibez::ui {

// "@apelido" (case-insensitive) marks a message as directed at `nickname`.
[[nodiscard]] bool Mentions(const QString& text, const QString& nickname);

// HTML for one message row, matching the chat panel style. `grouped` drops the
// author/time header for consecutive messages by the same author within a few
// minutes; a mention tints the row so it stands out when scrolling back.
[[nodiscard]] QString ChatMessageHtml(const ChatEntry& entry, const QString& authorColor,
                                      const QString& nickname, bool grouped);

// Two messages belong together when the author repeats within this window.
inline constexpr int kGroupingSeconds = 5 * 60;
[[nodiscard]] bool ShouldGroup(const ChatEntry& previous, const ChatEntry& next);

} // namespace vibez::ui
