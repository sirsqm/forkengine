// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once
#include "fe/core/Error.h"
#include <string>

namespace fe::editor {
// Export the saved project using the tools beside the editor, then launch it.
[[nodiscard]] Error build_and_run(const std::string& project_file);
[[nodiscard]] Error create_template_project(const std::string& template_name, const std::string& destination);
} // namespace fe::editor
