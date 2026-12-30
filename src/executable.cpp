// SPDX-FileCopyrightText: Copyright (c) 2026 XSigma

#include "xscript/executable.h"

#include "model.h"

#include <algorithm>
#include <charconv>
#include <set>

namespace xscript::exec
{
namespace
{
using detail::op;
using detail::value_type;

// Longer unshared chains are split, so neither lowering nor a block grows deep.
constexpr unsigned    kInlineDepth = 64;
constexpr std::size_t kMaxCells    = std::size_t{1} << 28U;

[[noreturn]] void invalid(const std::string& reason)
{
    throw diagnostic("invalid executable IR: " + reason);
}

std::uint32_t narrow(std::size_t value)
{
    return static_cast<std::uint32_t>(value);
}

class lowering
{
public:
    explicit lowering(const ir::contract_ir& source)
        : source_(source), shared_(source.nodes_.size())
    {
        // A node read more than once gets its own block, so it runs once.
        std::vector<unsigned> uses(source.nodes_.size());
        std::vector<unsigned> depth(source.nodes_.size());
        for (std::size_t id = 0; id < source.nodes_.size(); ++id)
        {
            for (auto operand : source.nodes_[id].operands_)
            {
                ++uses[operand];
                depth[id] = std::max(depth[id], depth[operand] + 1);
            }
            if (depth[id] >= kInlineDepth)
            {
                shared_[id] = true;
                depth[id]   = 0;
            }
        }
        for (std::size_t id = 0; id < source.nodes_.size(); ++id)
        {
            const auto code = source.nodes_[id].op_;
            if (uses[id] > 1 && code != op::constant && code != op::input)
            {
                shared_[id] = true;
            }
        }
        for (const auto& rule : source.payments_)
        {
            shared_[rule.amount_] = true;
            for (const auto& test : rule.conditions_)
            {
                shared_[test.node_] = true;
            }
        }
    }

    executable run(std::span<const std::size_t> extra)
    {
        for (auto id : extra)
        {
            if (id >= source_.nodes_.size())
            {
                throw diagnostic("unknown register");
            }
            shared_[id] = true;
        }
        executable result;
        result.registers_ = source_.nodes_.size();
        result.slots_     = source_.slots_;
        result.spans_.reserve(source_.nodes_.size());
        for (const auto& node : source_.nodes_)
        {
            result.spans_.push_back(node.span_);
        }
        for (std::size_t id = 0; id < source_.nodes_.size(); ++id)
        {
            if (shared_[id])
            {
                code_.clear();
                emit(id, result);
                result.blocks_.push_back({narrow(id), code_});
            }
        }
        for (const auto& rule : source_.payments_)
        {
            const auto begin = narrow(result.conditions_.size());
            for (const auto& test : rule.conditions_)
            {
                result.conditions_.push_back(
                    {narrow(test.node_), static_cast<std::uint8_t>(test.expected_)});
            }
            result.outputs_.push_back(
                {narrow(rule.amount_), begin, narrow(result.conditions_.size())});
            result.payments_.push_back(rule.payment_);
        }
        for (auto id : extra)
        {
            const auto end = narrow(result.conditions_.size());
            result.outputs_.push_back({narrow(id), end, end});
            result.payments_.emplace_back();
        }
        return result;
    }

private:
    std::size_t add(instruction item)
    {
        code_.push_back(item);
        return code_.size() - 1;
    }
    void land(std::size_t jump) { code_[jump].target_ = narrow(code_.size()); }
    // Make the value of an operand available in its register.
    void operand(std::size_t id, executable& result)
    {
        if (shared_[id])
        {
            add({opcode::need, {}, narrow(id), narrow(id)});
        }
        else
        {
            emit(id, result);
        }
    }
    void emit(std::size_t id, executable& result)
    {
        const auto& node = source_.nodes_[id];
        const auto  dst  = narrow(id);
        const auto  at   = [&](std::size_t i) { return narrow(node.operands_[i]); };
        switch (node.op_)
        {
        case op::constant:
            add({opcode::constant, {}, dst, 0, 0, 0, 0, node.value_});
            return;
        case op::input:
        {
            auto& names = result.parameter_names_;
            auto  found = std::ranges::find(names, node.parameter_);
            auto  index = narrow(static_cast<std::size_t>(found - names.begin()));
            if (found == names.end())
            {
                names.push_back(node.parameter_);
                result.params_.push_back(node.value_);
            }
            add({opcode::parameter, {}, dst, index});
            return;
        }
        case op::observe:
            add({opcode::load,
                {},
                dst,
                narrow(node.slot_.value_or(0)),
                node.type_ == value_type::fx_rate   ? 1U
                : node.type_ == value_type::boolean ? 2U
                                                    : 0U});
            return;
        case op::state:
            operand(node.operands_[0], result);
            add({opcode::move, {}, dst, at(0)});
            return;
        case op::logical_and:
        case op::logical_or:
        {
            // The right side runs only if the left one does not decide.
            operand(node.operands_[0], result);
            add({opcode::move, {}, dst, at(0)});
            const auto unknown = add({opcode::jump_if_unknown, {}, 0, at(0)});
            const auto decided =
                add({node.op_ == op::logical_or ? opcode::jump_if_true : opcode::jump_if_false,
                    {},
                    0,
                    at(0)});
            operand(node.operands_[1], result);
            add({opcode::move, {}, dst, at(1)});
            land(unknown);
            land(decided);
            return;
        }
        case op::select:
        {
            operand(node.operands_[0], result);
            add({opcode::move, {}, dst, at(0)});
            const auto unknown = add({opcode::jump_if_unknown, {}, 0, at(0)});
            const auto other   = add({opcode::jump_if_false, {}, 0, at(0)});
            operand(node.operands_[1], result);
            add({opcode::move, {}, dst, at(1)});
            const auto done = add({opcode::jump});
            land(other);
            operand(node.operands_[2], result);
            add({opcode::move, {}, dst, at(2)});
            land(unknown);
            land(done);
            return;
        }
        default:
        {
            instruction    item{opcode::apply, node.op_, dst};
            std::uint32_t* args[] = {&item.a_, &item.b_, &item.c_};
            for (std::size_t i = 0; i < node.operands_.size(); ++i)
            {
                operand(node.operands_[i], result);
                *args[i] = at(i);
            }
            add(item);
        }
        }
    }

    const ir::contract_ir&   source_;
    std::vector<bool>        shared_;
    std::vector<instruction> code_;
};

double apply(kernel::context& c, const instruction& item)
{
    namespace k     = xscript::kernel;
    const auto   id = item.dst_;
    const double x  = c.value_[item.a_];
    const auto   y  = [&] { return c.value_[item.b_]; };
    switch (item.op_)
    {
    case op::add:
        return k::add(c, id, x, y());
    case op::subtract:
        return k::subtract(c, id, x, y());
    case op::multiply:
    case op::convert:
        return k::multiply(c, id, x, y());
    case op::divide:
        return k::divide(c, id, x, y());
    case op::inverse:
        return k::inverse(c, id, x);
    case op::less:
        return k::less(c, id, x, y());
    case op::less_equal:
        return k::less_equal(c, id, x, y());
    case op::greater:
        return k::greater(c, id, x, y());
    case op::greater_equal:
        return k::greater_equal(c, id, x, y());
    case op::equal:
        return k::equal(c, id, x, y());
    case op::not_equal:
        return k::not_equal(c, id, x, y());
    case op::logical_not:
        return k::logical_not(x);
    case op::minimum:
        return k::minimum(c, id, x, y());
    case op::maximum:
        return k::maximum(c, id, x, y());
    case op::absolute:
        return k::absolute(x);
    case op::clamp:
        return k::clamp(c, id, x, y(), c.value_[item.c_]);
    case op::exponential:
        return k::exponential(c, id, x);
    case op::logarithm:
        return k::logarithm(c, id, x);
    case op::square_root:
        return k::square_root(c, id, x);
    case op::power:
        return k::power(c, id, x, y());
    default:
        throw std::logic_error("expected an operator");
    }
}

// One block, until it finishes or needs a shared register.
void interpret(const std::vector<const block*>& table, kernel::context& c, std::uint32_t id)
{
    const auto& code = table[id]->code_;
    for (std::size_t pc = 0; pc < code.size();)
    {
        const auto& item = code[pc++];
        switch (item.code_)
        {
        case opcode::constant:
            c.value_[item.dst_] = item.constant_;
            break;
        case opcode::parameter:
            c.value_[item.dst_] = c.batch_->params_[item.a_];
            break;
        case opcode::load:
            c.value_[item.dst_] = item.b_ == 2 ? kernel::load_decision(c, item.dst_, item.a_)
                                               : kernel::load(c, item.dst_, item.a_, item.b_ == 1);
            break;
        case opcode::need:
            if (!c.ready(item.a_))
            {
                c.need(item.a_);
                return;
            }
            break;
        case opcode::apply:
            c.value_[item.dst_] = apply(c, item);
            break;
        case opcode::move:
            c.value_[item.dst_] = c.value_[item.a_];
            break;
        case opcode::jump:
            pc = item.target_;
            break;
        case opcode::jump_if_false:
            pc = c.value_[item.a_] == 0 ? item.target_ : pc;
            break;
        case opcode::jump_if_true:
            pc = c.value_[item.a_] != 0 ? item.target_ : pc;
            break;
        case opcode::jump_if_unknown:
            pc = kernel::unknown(c.value_[item.a_]) ? item.target_ : pc;
            break;
        }
        if (c.failed())
        {
            return;
        }
    }
    c.stamp_[id] = c.epoch_;
}

std::string number(double value)
{
    char buffer[32];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    return {buffer, result.ptr};
}

// Exact, unlike a decimal literal of unknown precision.
std::string literal(double value)
{
    char buffer[40];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::hex);
    std::string text(buffer, result.ptr);
    text.insert(text.starts_with('-') ? 1 : 0, "0x");
    return text;
}

constexpr std::string_view kernel_names[] = {"",
    "",
    "",
    "add",
    "subtract",
    "multiply",
    "divide",
    "less",
    "less_equal",
    "greater",
    "greater_equal",
    "equal",
    "not_equal",
    "",
    "",
    "logical_not",
    "minimum",
    "maximum",
    "absolute",
    "clamp",
    "exponential",
    "logarithm",
    "square_root",
    "power",
    "multiply",
    "inverse"};

std::string name(std::uint32_t id)
{
    std::string result = "r";
    result += std::to_string(id);
    return result;
}

std::string statement(const instruction& item)
{
    const auto dst    = name(item.dst_);
    const auto target = [&] { return "goto L" + std::to_string(item.target_) + ";"; };
    switch (item.code_)
    {
    case opcode::constant:
        return dst + " = " + literal(item.constant_) + ";";
    case opcode::parameter:
        return dst + " = c.batch_->params_[" + std::to_string(item.a_) + "];";
    case opcode::load:
        return dst + (item.b_ == 2 ? " = k::load_decision(c, " : " = k::load(c, ") +
               std::to_string(item.dst_) + ", " + std::to_string(item.a_) +
               (item.b_ == 2      ? ""
                   : item.b_ == 1 ? ", true"
                                  : ", false") +
               "); if (c.failed()) return;";
    case opcode::need:
    {
        const auto a = std::to_string(item.a_);
        return "if (!c.ready(" + a + ")) { c.need(" + a + "); return; } " + dst + " = c.value_[" +
               a + "];";
    }
    case opcode::apply:
    {
        const auto  count = detail::arity(item.op_);
        const bool  pure  = item.op_ == op::logical_not || item.op_ == op::absolute;
        std::string text  = dst + " = k::";
        text += kernel_names[static_cast<std::size_t>(item.op_)];
        text += pure ? "(" : "(c, " + std::to_string(item.dst_) + ", ";
        text += name(item.a_);
        if (count > 1)
        {
            text += ", " + name(item.b_);
        }
        if (count > 2)
        {
            text += ", " + name(item.c_);
        }
        return text + (pure ? ");" : "); if (c.failed()) return;");
    }
    case opcode::move:
        return dst + " = " + name(item.a_) + ";";
    case opcode::jump:
        return target();
    case opcode::jump_if_false:
        return "if (" + name(item.a_) + " == 0) " + target();
    case opcode::jump_if_true:
        return "if (" + name(item.a_) + " != 0) " + target();
    case opcode::jump_if_unknown:
        return "if (k::unknown(" + name(item.a_) + ")) " + target();
    }
    return {};
}

bool reads_a(opcode code)
{
    return code == opcode::apply || code == opcode::move || code == opcode::jump_if_false ||
           code == opcode::jump_if_true || code == opcode::jump_if_unknown;
}
}  // namespace

executable lower(const ir::contract_ir& representation)
{
    return lower(representation, {});
}

executable lower(
    const ir::contract_ir& representation, std::span<const std::size_t> extra_registers)
{
    ir::validate(representation);
    auto result = lowering(representation).run(extra_registers);
    validate(result);
    return result;
}

executable prepare(const contract& trade)
{
    return lower(ir::inspect(trade));
}

void validate(const executable& program)
{
    if (program.spans_.size() != program.registers_ ||
        program.payments_.size() != program.outputs_.size() ||
        program.params_.size() != program.parameter_names_.size())
    {
        invalid("table sizes disagree");
    }
    std::set<std::uint32_t> available;  // registers that have a block
    for (const auto& item : program.blocks_)
    {
        if (item.register_ >= program.registers_ ||
            (!available.empty() && item.register_ <= *available.rbegin()))
        {
            invalid("blocks must have ascending registers");
        }
        const auto size = item.code_.size();
        // Registers defined on every path to each instruction. Jumps go forward.
        std::vector<std::optional<std::set<std::uint32_t>>> entry(size + 1);
        entry[0].emplace();
        auto flow = [&](std::size_t to, const std::set<std::uint32_t>& defined)
        {
            if (!entry[to])
            {
                entry[to] = defined;
                return;
            }
            std::erase_if(*entry[to], [&](auto id) { return !defined.contains(id); });
        };
        for (std::size_t pc = 0; pc < size; ++pc)
        {
            if (!entry[pc])
            {
                invalid("unreachable instruction");
            }
            const auto& code    = item.code_[pc];
            auto        defined = entry[pc].value_or(std::set<std::uint32_t>{});
            const bool  jumps   = code.code_ >= opcode::jump;
            const bool  writes  = !jumps;
            if (code.code_ > opcode::jump_if_unknown || (writes && code.dst_ >= program.registers_))
            {
                invalid("unknown instruction or register");
            }
            if (reads_a(code.code_) && !defined.contains(code.a_))
            {
                invalid("a register is read before it is written");
            }
            if (code.code_ == opcode::apply)
            {
                const auto count = code.op_ <= ir::operation::inverse ? detail::arity(code.op_) : 0;
                if (count == 0 || kernel_names[static_cast<std::size_t>(code.op_)].empty())
                {
                    invalid("unknown operator");
                }
                if ((count > 1 && !defined.contains(code.b_)) ||
                    (count > 2 && !defined.contains(code.c_)))
                {
                    invalid("a register is read before it is written");
                }
            }
            if ((code.code_ == opcode::parameter && code.a_ >= program.params_.size()) ||
                (code.code_ == opcode::load && code.a_ >= program.slots_.size()) ||
                (code.code_ == opcode::need &&
                    (!available.contains(code.a_) || code.dst_ != code.a_)))
            {
                invalid("a parameter, slot or block is out of range");
            }
            if (writes)
            {
                defined.insert(code.dst_);
            }
            if (jumps)
            {
                if (code.target_ <= pc || code.target_ > size)
                {
                    invalid("a jump must go forward");
                }
                flow(code.target_, defined);
            }
            if (code.code_ != opcode::jump)
            {
                flow(pc + 1, defined);
            }
        }
        if (const auto& last = entry[size]; !last || !last->contains(item.register_))
        {
            invalid("a block does not write its register");
        }
        available.insert(item.register_);
    }
    for (const auto& output : program.outputs_)
    {
        if (!available.contains(output.amount_) || output.begin_ > output.end_ ||
            output.end_ > program.conditions_.size())
        {
            invalid("an output is out of range");
        }
    }
    for (const auto& test : program.conditions_)
    {
        if (!available.contains(test.register_))
        {
            invalid("a condition has no block");
        }
    }
}

std::string dump(const executable& program)
{
    static constexpr std::string_view names[] = {"constant",
        "parameter",
        "load",
        "need",
        "apply",
        "move",
        "jump",
        "jump_if_false",
        "jump_if_true",
        "jump_if_unknown"};
    std::string out = "xscript-exec " + std::to_string(kernel::kAbiVersion) + " registers " +
                      std::to_string(program.registers_) + "\n";
    for (const auto& item : program.blocks_)
    {
        out += "block " + name(item.register_) + "\n";
        for (std::size_t pc = 0; pc < item.code_.size(); ++pc)
        {
            const auto& code = item.code_[pc];
            out += "  " + std::to_string(pc) + " ";
            out += names[static_cast<std::size_t>(code.code_)];
            if (code.code_ == opcode::apply)
            {
                out += ' ';
                out += kernel_names[static_cast<std::size_t>(code.op_)];
            }
            out += " " + std::to_string(code.dst_) + " " + std::to_string(code.a_) + " " +
                   std::to_string(code.b_) + " " + std::to_string(code.c_) + " -> " +
                   std::to_string(code.target_) + " " + number(code.constant_) + "\n";
        }
    }
    for (const auto& output : program.outputs_)
    {
        out += "output " + name(output.amount_);
        for (auto i = output.begin_; i < output.end_; ++i)
        {
            out += (program.conditions_[i].expected_ != 0 ? " if " : " unless ") +
                   name(program.conditions_[i].register_);
        }
        out += '\n';
    }
    return out;
}

namespace
{
// The block functions and their dispatcher, for either target.
std::string emit_blocks(const executable& program, bool cuda)
{
    validate(program);
    std::string out =
        "#include \"xscript/kernel.h\"\nnamespace\n{\nnamespace k = xscript::kernel;\n";
    for (const auto& item : program.blocks_)
    {
        std::set<std::uint32_t>    locals;
        std::set<std::uint32_t>    labels;
        std::vector<std::uint32_t> order;
        for (const auto& code : item.code_)
        {
            if (code.code_ >= opcode::jump)
            {
                labels.insert(code.target_);
            }
            else if (locals.insert(code.dst_).second)
            {
                order.push_back(code.dst_);
            }
        }
        out += "XSCRIPT_HD void b" + std::to_string(item.register_) + "(k::context& c)\n{\n";
        for (auto id : order)
        {
            out += "    double " + name(id) + ";\n";
        }
        for (std::size_t pc = 0; pc <= item.code_.size(); ++pc)
        {
            if (labels.contains(static_cast<std::uint32_t>(pc)))
            {
                out += "L" + std::to_string(pc) + ":\n";
            }
            if (pc < item.code_.size())
            {
                out += "    " + statement(item.code_[pc]) + "\n";
            }
        }
        out +=
            "    c.set(" + std::to_string(item.register_) + ", " + name(item.register_) + ");\n}\n";
    }
    // The host takes a plain function: a functor would be inlined into the path
    // loop, which multiplies the compile time of long schedules.
    out +=
        cuda ? "struct dispatcher\n{\n    XSCRIPT_HD void operator()(k::context& c, std::uint32_t "
               "id) const\n"
             : "void dispatch(k::context& c, std::uint32_t id)\n";
    out += "    {\n        switch (id)\n        {\n";
    for (const auto& item : program.blocks_)
    {
        const auto id = std::to_string(item.register_);
        out.append("        case ").append(id).append(": b").append(id).append("(c); break;\n");
    }
    out += "        default: break;\n        }\n    }\n";
    out += cuda ? "};\n}  // namespace\n" : "}  // namespace\n";
    return out;
}
}  // namespace

std::string emit_cpp(const executable& program)
{
    return emit_blocks(program, false) +
           "extern \"C\" void xscript_kernel(const k::batch_view* batch, "
           "const k::workspace_view* space)\n{\n    k::run(*batch, *space, dispatch);\n}\n";
}

std::string emit_cuda(const executable& program)
{
    return emit_blocks(program, true) +
           "extern \"C\" __global__ void xscript_kernel(k::batch_view batch, k::workspace_view "
           "space)\n"
           "{\n"
           "    const std::size_t path = std::size_t(blockIdx.x) * blockDim.x + threadIdx.x;\n"
           "    if (path >= batch.paths_)\n    {\n        return;\n    }\n"
           "    const std::size_t first = path * batch.registers_;\n"
           "    for (std::size_t i = 0; i < batch.registers_; ++i)\n    {\n"
           "        space.stamp_[first + i] = 0;\n    }\n"
           "    dispatcher blocks;\n"
           "    k::run_path(batch, space.value_ + first, space.stamp_ + first, "
           "space.stack_ + first, 1,\n        path, blocks);\n}\n";
}

void path_batch::set(std::size_t slot, std::size_t path, double value)
{
    if (path >= paths_ || slot >= values_.size() / paths_ || slot >= present_.size() / paths_)
    {
        throw diagnostic("invalid batch coordinates");
    }
    const auto at   = slot * paths_ + path;
    values_.at(at)  = value;
    present_.at(at) = 1;
}

path_batch make_batch(const executable& program, std::size_t paths)
{
    const auto rows = std::max<std::size_t>({program.slots_.size(), program.outputs_.size(), 1});
    if (paths > kMaxCells / rows)
    {
        throw diagnostic("batch is too large");
    }
    path_batch result;
    result.paths_ = paths;
    result.values_.assign(program.slots_.size() * paths, 0);
    result.present_.assign(program.slots_.size() * paths, 0);
    for (std::size_t slot = 0; slot < program.slots_.size(); ++slot)
    {
        if (const auto known = program.slots_[slot].known_)
        {
            for (std::size_t path = 0; path < paths; ++path)
            {
                result.set(slot, path, *known);
            }
        }
    }
    return result;
}

path_batch make_batch(const executable& program, std::span<const fixings> scenarios)
{
    auto result = make_batch(program, scenarios.size());
    for (std::size_t slot = 0; slot < program.slots_.size(); ++slot)
    {
        if (program.slots_[slot].known_)
        {
            continue;
        }
        const auto key = program.slots_[slot].key();
        for (std::size_t path = 0; path < scenarios.size(); ++path)
        {
            if (auto found = scenarios[path].find(key); found != scenarios[path].end())
            {
                result.set(slot, path, found->second);
            }
        }
    }
    return result;
}

void run(const executable& program,
    const path_batch&      batch,
    workspace&             space,
    kernel::entry_point    compiled)
{
    const auto cells = program.slots_.size() * batch.paths_;
    if (batch.values_.size() != cells || batch.present_.size() != cells)
    {
        throw diagnostic("batch does not match the program");
    }
    space.value_.resize(program.registers_);
    space.stamp_.resize(program.registers_, 0);
    space.stack_.resize(program.registers_);
    auto& results  = space.results_;
    results.paths_ = batch.paths_;
    results.amounts_.resize(program.outputs_.size() * batch.paths_);
    results.paid_.resize(program.outputs_.size() * batch.paths_);
    results.status_.resize(batch.paths_);
    const kernel::batch_view     view{batch.paths_,
        program.registers_,
        program.params_.data(),
        batch.values_.data(),
        batch.present_.data(),
        program.outputs_.data(),
        program.outputs_.size(),
        program.conditions_.data(),
        results.amounts_.data(),
        results.paid_.data(),
        results.status_.data()};
    const kernel::workspace_view scratch{
        space.value_.data(), space.stamp_.data(), space.stack_.data(), &space.epoch_};
    if (compiled != nullptr)
    {
        compiled(&view, &scratch);
        return;
    }
    validate(program);
    std::vector<const block*> table(program.registers_);
    for (const auto& item : program.blocks_)
    {
        table[item.register_] = &item;
    }
    kernel::run(
        view, scratch, [&](kernel::context& c, std::uint32_t id) { interpret(table, c, id); });
}

std::string describe(const executable& program, const kernel::path_status& status)
{
    using code = kernel::status_code;
    if (status.code_ == code::ok)
    {
        return {};
    }
    if (status.code_ == code::missing_fixing)
    {
        const auto key = program.slots_.at(status.index_).key();
        return "missing fixing " + key.index_ + "@" + iso_date(key.date_);
    }
    const auto& span = program.spans_.at(status.index_);
    std::string text = std::to_string(span.line_) + ":" + std::to_string(span.column_) + ": ";
    switch (status.code_)
    {
    case code::division_by_zero:
        return text + "division by zero";
    case code::clamp_bounds:
        return text + "clamp bounds are reversed";
    case code::log_non_positive:
        return text + "logarithm of a non-positive value";
    case code::sqrt_negative:
        return text + "square root of a negative value";
    case code::non_finite_result:
        return text + "non-finite result";
    default:
        break;
    }
    std::string index;
    for (const auto& item : program.blocks_)
    {
        for (const auto& step : item.code_)
        {
            if (step.code_ == opcode::load && step.dst_ == status.index_)
            {
                index = program.slots_.at(step.a_).key().index_;
            }
        }
    }
    if (status.code_ == code::invalid_decision)
    {
        return text + "exercise decision must be 0 or 1 for " + index;
    }
    return text +
           (status.code_ == code::non_finite_fixing ? "non-finite fixing for "
                                                    : "non-positive FX fixing for ") +
           index;
}

std::vector<cash_flow> cash_flows(
    const executable& program, const path_results& results, std::size_t path)
{
    if (const auto& status = results.status_.at(path); status.code_ != kernel::status_code::ok)
    {
        throw diagnostic(describe(program, status));
    }
    std::vector<cash_flow> result;
    for (std::size_t k = 0; k < program.payments_.size(); ++k)
    {
        const auto at = k * results.paths_ + path;
        if (results.paid_.at(at) != 0)
        {
            result.push_back({program.payments_[k], results.amounts_.at(at)});
        }
    }
    std::stable_sort(result.begin(),
        result.end(),
        [](const auto& a, const auto& b) { return a.payment_.date_ < b.payment_.date_; });
    return result;
}
}  // namespace xscript::exec
