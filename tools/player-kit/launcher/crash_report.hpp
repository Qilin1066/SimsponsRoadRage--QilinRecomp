#pragma once

#include "kit.hpp"
#include "process.hpp"

namespace qilin::launcher {

// Uses the same data path as the Road Rage desktop runner.
std::filesystem::path runner_capture_folder(const Kit& kit, const Command& game);

// Saves a private archive under kit.work and returns its path.
std::expected<std::filesystem::path, std::string> save_crash_report(const Kit& kit, const std::filesystem::path& captures,
                                                                  unsigned long exit_code);

}  // namespace qilin::launcher
