// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// The emulated CUDA kernel against the block interpreter.

#include "xscript/executable.h"

#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

void emulate(
    const xscript::kernel::batch_view& batch, const xscript::kernel::workspace_view& space);

int main()
try
{
    namespace ex = xscript::exec;
    std::ifstream     input("Examples/TwoDateNote.trade");
    const std::string source(std::istreambuf_iterator<char>{input}, {});
    const auto        program = ex::prepare(xscript::bind(xscript::parse(source),
               {{"issuer", "A"}, {"holder", "B"}, {"index", "X"}, {"initial", "100"}}));

    // More paths than one block, with gaps and every branch.
    constexpr std::size_t paths    = 23;
    auto                  batch    = ex::make_batch(program, paths);
    const double          levels[] = {120, 95, 55, 0};
    for (std::size_t slot = 0; slot < program.slots_.size(); ++slot)
    {
        for (std::size_t p = 0; p < paths; ++p)
        {
            if (p % 7 != 3 + slot)
            {
                batch.set(slot, p, levels[(p + slot) % 4]);
            }
        }
    }
    ex::workspace expected;
    ex::run(program, batch, expected);

    const auto                                cells = program.registers_ * paths;
    std::vector<double>                       value(cells);
    std::vector<std::uint32_t>                stamp(cells);
    std::vector<std::uint32_t>                stack(cells);
    std::vector<double>                       amounts(program.outputs_.size() * paths);
    std::vector<std::uint8_t>                 paid(program.outputs_.size() * paths);
    std::vector<xscript::kernel::path_status> status(paths);
    std::uint32_t                             epoch = 0;
    emulate({paths,
                program.registers_,
                program.params_.data(),
                batch.values_.data(),
                batch.present_.data(),
                program.outputs_.data(),
                program.outputs_.size(),
                program.conditions_.data(),
                amounts.data(),
                paid.data(),
                status.data()},
        {value.data(), stamp.data(), stack.data(), &epoch});

    const auto& results = expected.results_;
    std::size_t missing = 0;
    for (std::size_t p = 0; p < paths; ++p)
    {
        missing += status[p].code_ == xscript::kernel::status_code::missing_fixing ? 1 : 0;
        if (status[p].code_ != results.status_[p].code_ ||
            status[p].index_ != results.status_[p].index_)
        {
            std::cerr << "status differs on path " << p << '\n';
            return 1;
        }
    }
    if (amounts != results.amounts_ || paid != results.paid_ || missing == 0)
    {
        std::cerr << "results differ\n";
        return 1;
    }
    std::cout << "Emulated CUDA kernel matches\n";
    return 0;
}
catch (const std::exception& e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
