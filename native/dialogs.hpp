#pragma once

#include "core.hpp"

#include <optional>

class QWidget;

namespace launcher {

std::optional<Game> editGameDialog(QWidget* parent, const Game* game, const QString& managedDirectory);
std::optional<Runtime> editRuntimeDialog(QWidget* parent, const Runtime& runtime, const QString& profileDirectory);

} // namespace launcher
