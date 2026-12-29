// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#pragma once

#include "xscript/executable.h"

#include <chrono>
#include <memory>

/// Optional: turns a program into native code with the C++ compiler of the host.
/// POSIX only. The sources it compiles come from emit_cpp, never from a trade
/// file, and the compiler is started directly, without a shell.
namespace xscript::exec
{
struct compile_options
{
    std::string          compiler_ = "c++";   ///< a path, or a name found in PATH
    std::string          include_directory_;  ///< holds xscript/kernel.h
    std::chrono::seconds timeout_{120};
    std::size_t          max_source_bytes_ = std::size_t{16} << 20U;
};

/// Immutable native code. Safe to run from several threads, each with its own
/// workspace.
class compiled_kernel
{
public:
    kernel::entry_point entry() const { return entry_; }

private:
    friend class compiler;
    std::shared_ptr<void> library_;
    kernel::entry_point   entry_ = nullptr;
};

class compiler
{
public:
    explicit compiler(compile_options options);
    ~compiler();
    compiler(const compiler&)            = delete;
    compiler& operator=(const compiler&) = delete;

    /// Compiles once per distinct source. Strict floating point. Throws
    /// diagnostic on failure, with the compiler's messages.
    std::shared_ptr<const compiled_kernel> compile(const executable& program);
    std::size_t                            compilations() const;

private:
    struct impl;
    std::unique_ptr<impl> impl_;
};
}  // namespace xscript::exec
