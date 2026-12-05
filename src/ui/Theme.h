// SPDX-License-Identifier: MIT
#pragma once

#include "core/Session.h"

#include <QPalette>

namespace inkwell::theme {

/// The colours of @p theme. For Theme::System, the system's own palette.
[[nodiscard]] QPalette palette(Theme theme);

/// Colours the whole application with @p theme, at once and in every window.
/// Theme::System goes back to the system's colours and follows them again
/// when they change.
void apply(Theme theme);

} // namespace inkwell::theme
