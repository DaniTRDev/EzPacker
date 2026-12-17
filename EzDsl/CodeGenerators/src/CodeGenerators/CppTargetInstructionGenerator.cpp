#include "CodeGenerators/CppTargetInstructionGenerator.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Sema/Symbol.h"
#include "Sema/SymbolTable.h"
#include "Sema/Symbols/TargetSymbols.h"
#include <algorithm>
#include <cctype>

namespace CodeGenerators
{

namespace
{

// Maps a target-operand direction to the MirOperandFlag read/write flag it implies.
std::string DirectionToFlag(DSL::Ast::TargetInstDef::OperandDirection dir)
{
    switch (dir)
    {
        case DSL::Ast::TargetInstDef::OperandDirection::Out:
            return "MirOperandFlag::Write";
        case DSL::Ast::TargetInstDef::OperandDirection::InOut:
            return "MirOperandFlag::ReadWrite";
        case DSL::Ast::TargetInstDef::OperandDirection::In:
        default:
            return "MirOperandFlag::Read";
    }
}

// Joins the declared flag names into a `|`-separated MirInstructionFlags expression.
std::string FlagsToCpp(const std::pmr::vector<std::string_view> &flags)
{
    if (flags.empty())
    {
        return "MirInstructionFlags::None";
    }

    std::string res;
    for (size_t i = 0; i < flags.size(); ++i)
    {
        if (i > 0)
        {
            res += " | ";
        }
        res += "MirInstructionFlags::" + std::string(flags[i]);
    }
    return res;
}

} // namespace

// Binds the generator to its diagnostics/symbols and normalizes an empty target name to "Target".
CppTargetInstructionGenerator::CppTargetInstructionGenerator(DiagnosticCollector *collector,
                                                             SymbolTable *table,
                                                             std::filesystem::path outPath,
                                                             std::string targetName,
                                                             std::string namespaceRoot) :
    CodeGenerator("CodeGenerators::TargetInstructions", collector, table, std::move(outPath)),
    m_targetName(SanitizeCppIdentifier(targetName, "Target")), m_namespaceRoot(std::move(namespaceRoot))
{
}

// Collects the parsed target instruction symbols that are attached to the symbol table.
std::vector<const Symbol *> CppTargetInstructionGenerator::collectInstructionSymbols() const
{
    if (!m_table)
    {
        return {};
    }

    return m_table->collect<Symbols::TargetInstructionSymbol>(SymbolType::TargetInstruction);
}

// Resolves the header/source destinations, emits both artifacts, and reports combined success.
bool CppTargetInstructionGenerator::run()
{
    if (!beginGeneration())
    {
        return false;
    }

    std::string defaultBaseName = std::format("{}TargetInstructionTable", m_targetName);
    auto [headerPath, sourcePath] = resolveHeaderAndSourcePaths(defaultBaseName);

    auto instSymbols = collectInstructionSymbols();

    CppSourceEmitter headerEmitter;
    CppSourceEmitter sourceEmitter;

    emitHeader(headerEmitter, instSymbols);
    emitSource(sourceEmitter, instSymbols);

    return writeHeaderAndSource({ headerPath, sourcePath }, headerEmitter.view(), sourceEmitter.view());
}

// Emits an include-guarded header declaring the compact opcode enum and lookup entry points.
void CppTargetInstructionGenerator::emitHeader(CppSourceEmitter &emitter,
                                               const std::vector<const Symbol *> &instSymbols) const
{
    std::string guard = std::format("EZTARGETS_{}_TARGET_INSTRUCTION_TABLE_H", StrToUpper(m_targetName));
    emitter.emitIncludeGuardStart(guard);
    emitter.emitBlankLine();
    emitter.emitBanner("CppTargetInstructionGenerator");
    emitter.emitBlankLine();

    emitter.emitInclude("Instruction/MirTargetInstructionDesc.h");
    emitter.emitInclude("Descriptors/TargetDesc.h");
    emitter.emitLine("#include <cstdint>");
    emitter.emitLine("#include <cstddef>");
    emitter.emitBlankLine();

    std::string ns = std::format("{}::{}TargetInst", m_namespaceRoot, m_targetName);
    {
        auto nsScope = emitter.enterNamespace(ns);

        emitter.emitLine("enum OpCode : size_t");
        {
            auto enumScope = emitter.enterBlock();
            for (size_t i = 0; i < instSymbols.size(); ++i)
            {
                const auto *sym = instSymbols[i];
                const auto *data = sym->getIf<Symbols::TargetInstructionSymbol>();
                emitter.emitLine("{} = {},", data->m_name, i + 1);
            }
            emitter.emitLine("OPCODE_COUNT = {}", instSymbols.size() + 1);
        }
        emitter.emitLine(";");
        emitter.emitBlankLine();

        emitter.emitLine("const MirTargetInstructionDesc *getTargetDesc(OpCode op);");
        emitter.emitLine("const MirTargetInstructionDesc *findTargetDesc(std::string_view mnemonic);");
        emitter.emitLine("void initializeTargetInstructionTable(::TargetDesc *target);");
    }

    emitter.emitBlankLine();
    emitter.emitIncludeGuardEnd(guard);
}

// Emits the static descriptor table plus the opcode lookup and initialization routines.
void CppTargetInstructionGenerator::emitSource(CppSourceEmitter &emitter,
                                               const std::vector<const Symbol *> &instSymbols) const
{
    emitter.emitBanner("CppTargetInstructionGenerator");
    emitter.emitBlankLine();

    emitter.emitInclude(std::format("{}TargetInstructionTable.h", m_targetName));
    emitter.emitInclude("Descriptors/TargetDesc.h");
    emitter.emitInclude("Operand/MirRegisterClass.h");
    emitter.emitInclude("Operand/MirRegisterBank.h");
    emitter.emitInclude("Operand/MirRegisterReference.h");
    emitter.emitLine("#include <string_view>");
    emitter.emitLine("#include <cstring>");
    emitter.emitLine("#include <cctype>");
    emitter.emitBlankLine();

    std::string ns = std::format("{}::{}TargetInst", m_namespaceRoot, m_targetName);
    {
        auto nsScope = emitter.enterNamespace(ns);

        emitter.emitLine("static MirTargetInstructionDesc s_descs[] =");
        {
            auto arrayScope = emitter.enterBlock();
            for (size_t i = 0; i < instSymbols.size(); ++i)
            {
                const auto *sym = instSymbols[i];
                const auto *data = sym->getIf<Symbols::TargetInstructionSymbol>();

                // Build operand flags string
                std::string flagsList = "{ ";
                for (size_t opIdx = 0; opIdx < data->m_operands.size(); ++opIdx)
                {
                    if (opIdx > 0)
                        flagsList += ", ";
                    flagsList += DirectionToFlag(data->m_operands[opIdx].m_direction);
                }
                flagsList += " }";

                // Build dummy operand classes string (nullptrs)
                std::string classList = "{ ";
                for (size_t opIdx = 0; opIdx < data->m_operands.size(); ++opIdx)
                {
                    if (opIdx > 0)
                        classList += ", ";
                    classList += "nullptr";
                }
                classList += " }";

                std::string targetFlagsStr = FlagsToCpp(data->m_flags);

                // Each entry is keyed off its enumerator; operand constraints/banks are filled in later.
                emitter.emitLine("MirTargetInstructionDesc(");
                emitter.indent();
                emitter.emitLine("\"{}\",", data->m_name);
                emitter.emitLine("static_cast<size_t>({}),", data->m_name);
                emitter.emitLine("{},", flagsList);
                emitter.emitLine("{},", classList);
                emitter.emitLine("{},", "{ /* implicit defs */ }");
                emitter.emitLine("{},", "{ /* implicit uses */ }");
                emitter.emitLine("{}", targetFlagsStr);
                emitter.dedent();
                emitter.emitLine("),");
            }
        }
        emitter.emitLine(";");
        emitter.emitBlankLine();

        // getTargetDesc
        emitter.emitLine("const MirTargetInstructionDesc *getTargetDesc(OpCode op)");
        {
            auto fnScope = emitter.enterBlock();
            emitter.emitLine("if (op == 0 || static_cast<size_t>(op) >= static_cast<size_t>(OPCODE_COUNT))");
            {
                auto ifScope = emitter.enterBlock();
                emitter.emitLine("return nullptr;");
            }
            emitter.emitLine("return &s_descs[static_cast<size_t>(op) - 1];");
        }
        emitter.emitBlankLine();

        // findTargetDesc
        emitter.emitLine("const MirTargetInstructionDesc *findTargetDesc(std::string_view mnemonic)");
        {
            auto fnScope = emitter.enterBlock();
            emitter.emitLine("auto equalsIgnoreCase = [](std::string_view a, const char *b) -> bool {");
            emitter.indent();
            emitter.emitLine("if (!b) return false;");
            emitter.emitLine("size_t bLen = std::strlen(b);");
            emitter.emitLine("if (a.size() != bLen) return false;");
            emitter.emitLine("for (size_t i = 0; i < a.size(); ++i)");
            emitter.emitLine("{");
            emitter.indent();
            emitter.emitLine("if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))");
            emitter.indent();
            emitter.emitLine("return false;");
            emitter.dedent();
            emitter.dedent();
            emitter.emitLine("}");
            emitter.emitLine("return true;");
            emitter.dedent();
            emitter.emitLine("};");
            emitter.emitBlankLine();
            emitter.emitLine("for (size_t i = 0; i < static_cast<size_t>(OPCODE_COUNT) - 1; ++i)");
            emitter.emitLine("{");
            emitter.indent();
            emitter.emitLine("if (equalsIgnoreCase(mnemonic, s_descs[i].getName()))");
            emitter.emitLine("{");
            emitter.indent();
            emitter.emitLine("return &s_descs[i];");
            emitter.dedent();
            emitter.emitLine("}");
            emitter.dedent();
            emitter.emitLine("}");
            emitter.emitLine("return nullptr;");
        }
        emitter.emitBlankLine();

        // initializeTargetInstructionTable
        emitter.emitLine("void initializeTargetInstructionTable(::TargetDesc *target)");
        {
            auto fnScope = emitter.enterBlock();
            emitter.emitLine("if (!target) return;");
            emitter.emitBlankLine();
            // Encoding ids are 1-based to match the opcode enum, which reserves 0 for invalid.
            emitter.emitLine("for (size_t i = 0; i < static_cast<size_t>(OPCODE_COUNT) - 1; ++i)");
            {
                auto loopScope = emitter.enterBlock();
                emitter.emitLine("s_descs[i].setEncodingId(i + 1);");
            }
            emitter.emitBlankLine();
            emitter.emitLine("auto findClass = [&](std::string_view name) -> MirRegisterClass * {");
            emitter.indent();
            emitter.emitLine("for (auto *bank : target->getAvailableRegisterBanks())");
            emitter.emitLine("{");
            emitter.indent();
            emitter.emitLine("if (!bank) continue;");
            emitter.emitLine("if (auto *rc = bank->getClass(name)) return rc;");
            emitter.dedent();
            emitter.emitLine("}");
            emitter.emitLine("return nullptr;");
            emitter.dedent();
            emitter.emitLine("};");
            emitter.emitBlankLine();

            // Resolve implicit DEF/USE register names against the target's register banks and record them
            // as physical refs. Unresolvable names degrade to a no-op because the descriptor setters
            // ignore non-physical references (default-constructed MirRegisterRef is virtual).
            emitter.emitLine("auto findReg = [&](std::string_view name) -> MirRegisterRef {");
            emitter.indent();
            emitter.emitLine("for (auto *bank : target->getAvailableRegisterBanks())");
            emitter.emitLine("{");
            emitter.indent();
            emitter.emitLine("if (!bank) continue;");
            emitter.emitLine("for (const auto &entry : bank->getClasses())");
            emitter.emitLine("{");
            emitter.indent();
            emitter.emitLine("if (auto *desc = entry.second->getReg(name)) return MirRegisterRef::preg(desc);");
            emitter.dedent();
            emitter.emitLine("}");
            emitter.dedent();
            emitter.emitLine("}");
            emitter.emitLine("return MirRegisterRef{};");
            emitter.dedent();
            emitter.emitLine("};");
            emitter.emitBlankLine();

            for (size_t i = 0; i < instSymbols.size(); ++i)
            {
                const auto *sym = instSymbols[i];
                const auto *data = sym->getIf<Symbols::TargetInstructionSymbol>();
                if (!data || (data->m_implicitDefs.empty() && data->m_implicitUses.empty()))
                {
                    continue;
                }
                // The descriptor table is process-static while the resolved register class pointers belong to
                // the target instance performing initialization, so reset this entry before re-adding. Without
                // the reset, repeated initializations (one per TargetDesc construction) would accumulate stale
                // class pointers from destroyed compilations alongside duplicates of the current ones.
                emitter.emitLine("s_descs[{}].clearImplicitDefs();", i);
                emitter.emitLine("s_descs[{}].clearImplicitUses();", i);
                for (const auto &def : data->m_implicitDefs)
                {
                    emitter.emitLine("s_descs[{}].addImplicitDef(findReg(\"{}\"));", i, def);
                }
                for (const auto &use : data->m_implicitUses)
                {
                    emitter.emitLine("s_descs[{}].addImplicitUse(findReg(\"{}\"));", i, use);
                }
            }
            emitter.emitBlankLine();

            // Resolve every declared operand register class against the target's register banks.
            for (size_t i = 0; i < instSymbols.size(); ++i)
            {
                const auto *sym = instSymbols[i];
                const auto *data = sym->getIf<Symbols::TargetInstructionSymbol>();
                for (size_t opIdx = 0; opIdx < data->m_operands.size(); ++opIdx)
                {
                    const auto &op = data->m_operands[opIdx];
                    if (!op.m_regClassOrType.empty())
                    {
                        emitter.emitLine("s_descs[{}].setOperandClass({}, findClass(\"{}\"));",
                                         i,
                                         opIdx,
                                         op.m_regClassOrType);
                    }
                }
            }
        }
    }
}

} // namespace CodeGenerators
