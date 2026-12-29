// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "xscript/compiler.h"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <dlfcn.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

// POSIX requires the declaration from the program that uses it.
extern char** environ;  // NOLINT(readability-redundant-declaration)

namespace xscript::exec
{
namespace
{
// Private to this process, removed on destruction.
class scratch_directory
{
public:
    scratch_directory()
    {
        auto pattern = (std::filesystem::temp_directory_path() / "xscript-XXXXXX").string();
        if (::mkdtemp(pattern.data()) == nullptr)
        {
            throw diagnostic("cannot create a temporary directory");
        }
        path_ = pattern;
    }
    ~scratch_directory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    scratch_directory(const scratch_directory&)                      = delete;
    scratch_directory&           operator=(const scratch_directory&) = delete;
    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

std::string messages(const std::filesystem::path& log)
{
    std::ifstream         input(log);
    std::string           text(std::istreambuf_iterator<char>{input}, {});
    constexpr std::size_t limit = 4000;
    if (text.size() > limit)
    {
        text.resize(limit);
    }
    return text;
}

void execute(std::vector<std::string> arguments,
    const std::filesystem::path&      log,
    std::chrono::seconds              timeout)
{
    std::vector<char*> argv;
    argv.reserve(arguments.size() + 1);
    for (auto& argument : arguments)
    {
        argv.push_back(argument.data());
    }
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions{};
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(
        &actions, STDERR_FILENO, log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    // Its own process group, so a timeout also stops the compiler's children.
    posix_spawnattr_t attributes{};
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attributes, 0);
    pid_t     child = 0;
    const int error = ::posix_spawnp(&child, argv[0], &actions, &attributes, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    if (error != 0)
    {
        throw diagnostic("cannot start the compiler " + arguments.front());
    }

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    int        status   = 0;
    for (;;)
    {
        const auto done = ::waitpid(child, &status, WNOHANG);
        if (done == child)
        {
            break;
        }
        if (done < 0 && errno != EINTR)
        {
            throw diagnostic("lost the compiler process");
        }
        if (std::chrono::steady_clock::now() >= deadline)
        {
            ::kill(-child, SIGKILL);
            ::waitpid(child, &status, 0);
            throw diagnostic("compilation timed out");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    {
        throw diagnostic("compilation failed: " + messages(log));
    }
}
}  // namespace

struct compiler::impl
{
    compile_options                                               options_;
    mutable std::mutex                                            mutex_;
    std::map<std::string, std::shared_ptr<const compiled_kernel>> cache_;
    std::size_t                                                   compilations_ = 0;
};

compiler::compiler(compile_options options) : impl_(std::make_unique<impl>())
{
    impl_->options_ = std::move(options);
}

compiler::~compiler() = default;

std::size_t compiler::compilations() const
{
    const std::scoped_lock lock(impl_->mutex_);
    return impl_->compilations_;
}

std::shared_ptr<const compiled_kernel> compiler::compile(const executable& program)
{
    const auto& options = impl_->options_;
    const auto  source  = emit_cpp(program);
    if (source.size() > options.max_source_bytes_)
    {
        throw diagnostic("generated source is too large");
    }
    const std::scoped_lock lock(impl_->mutex_);
    if (auto found = impl_->cache_.find(source); found != impl_->cache_.end())
    {
        return found->second;
    }

    const scratch_directory directory;
    const auto              unit    = directory.path() / "kernel.cpp";
    const auto              library = directory.path() / "kernel.so";
    std::ofstream(unit) << source;
    execute({options.compiler_,
                "-std=c++20",
                "-O2",
                "-fno-fast-math",
                "-ffp-contract=off",
                "-fPIC",
                "-shared",
                "-I" + options.include_directory_,
                unit.string(),
                "-o",
                library.string()},
        directory.path() / "compiler.log",
        options.timeout_);

    auto  result = std::make_shared<compiled_kernel>();
    void* handle = ::dlopen(library.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr)
    {
        throw diagnostic("cannot load the compiled kernel");
    }
    // The mapping outlives the file, so the directory can go now.
    result->library_ = std::shared_ptr<void>(handle, [](void* x) { ::dlclose(x); });
    result->entry_ =
        reinterpret_cast<kernel::entry_point>(::dlsym(handle, "xscript_kernel"));  // NOLINT
    if (result->entry_ == nullptr)
    {
        throw diagnostic("the compiled kernel has no entry point");
    }
    ++impl_->compilations_;
    impl_->cache_.emplace(source, result);
    return result;
}
}  // namespace xscript::exec
