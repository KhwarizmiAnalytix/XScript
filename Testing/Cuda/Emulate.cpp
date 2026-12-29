// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

// Writes the CUDA source of one contract between a host stand-in for the CUDA
// qualifiers and thread indices. The result checks the source and its indexing
// on the CPU. It is no substitute for nvcc and a GPU.

#include "xscript/executable.h"

#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

int main(int argc, char** argv)
try
{
    if (argc != 2)
    {
        return 1;
    }
    std::ifstream     input("Examples/TwoDateNote.trade");
    const std::string source(std::istreambuf_iterator<char>{input}, {});
    const auto        trade = xscript::bind(xscript::parse(source),
               {{"issuer", "A"}, {"holder", "B"}, {"index", "X"}, {"initial", "100"}});
    std::ofstream     out(argv[1]);
    out << "#define __global__\n"
           "struct dim3 { unsigned x; };\n"
           "inline thread_local dim3 blockIdx{0}, blockDim{1}, threadIdx{0};\n"
        << xscript::exec::emit_cuda(xscript::exec::prepare(trade))
        << "void emulate(const xscript::kernel::batch_view& batch,\n"
           "    const xscript::kernel::workspace_view& space)\n"
           "{\n"
           "    blockDim.x = 4;\n"
           "    for (std::size_t p = 0; p < batch.paths_ + 3; ++p)\n"
           "    {\n"
           "        blockIdx.x = static_cast<unsigned>(p / 4);\n"
           "        threadIdx.x = static_cast<unsigned>(p % 4);\n"
           "        xscript_kernel(batch, space);\n"
           "    }\n"
           "}\n";
    return out ? 0 : 1;
}
catch (const std::exception& e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
