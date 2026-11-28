#include "CodeGenerators/CppMirTypeTableGenerator.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Sema/EnumNames.h"
#include "Sema/Symbol.h"
#include "Sema/SymbolTable.h"

namespace CodeGenerators
{

namespace
{

// Maps a DSL type kind to the generated MirTypeKind enumerator (shared canonical spelling + prefix).
std::string KindToEnumString(DSL::Ast::TypeDef::TypeKind kind)
{
    const std::string_view name = Sema::EnumNames::typeKindName(kind);
    if (name == "Unknown")
    {
        return "MirTypeKind::Integer";
    }
    return std::format("MirTypeKind::{}", name);
}

} // namespace

// Binds the generator to its diagnostics/symbols and records which artifacts may be emitted.
CppMirTypeTableGenerator::CppMirTypeTableGenerator(DiagnosticCollector *collector,
                                                   SymbolTable *table,
                                                   std::filesystem::path outPath,
                                                   MirTypeTableGenWorkingMode mode) :
    CodeGenerator("CodeGenerators::MirTypeTable", collector, table, std::move(outPath)), m_mode(mode)
{
}

// Flattens every type symbol into a TypeEntry with derived field/getter names and compact id.
std::vector<CppMirTypeTableGenerator::TypeEntry> CppMirTypeTableGenerator::collectTypes() const
{
    std::vector<TypeEntry> collectedTypes;
    if (!m_table)
    {
        return collectedTypes;
    }

    for (const Symbol *sym : m_table->collect<Symbols::TypeSymbol>(SymbolType::Type))
    {
        const auto *data = sym->getIf<Symbols::TypeSymbol>();
        if (!data)
        {
            continue;
        }

        std::string typeName(sym->getName());

        collectedTypes.push_back(TypeEntry{ .m_name = typeName,
                                            .m_bitWidth = data->m_bitWidth,
                                            .m_alignment = data->m_alignment,
                                            .m_kind = data->m_kind,
                                            .m_fieldName = std::format("m_{}Type", typeName),
                                            .m_getterName = typeName,
                                            .m_compactId = data->m_compactId });
    }

    return collectedTypes;
}

// Emits the generated MirTypeTable header: compact ids, accessors, fields and interning caches.
void CppMirTypeTableGenerator::emitHeader(CppSourceEmitter &emitter, const std::vector<TypeEntry> &types) const
{
    emitter.emitIncludeGuardStart("EZMIR_MIR_TYPE_TABLE_H");
    emitter.emitBlankLine();
    emitter.emitBanner("CppMirTypeTableGenerator");
    emitter.emitBlankLine();

    emitter.emitInclude("EzCoreCommon.h");
    emitter.emitInclude("Type/MirType.h");
    emitter.emitInclude("array", true);
    emitter.emitInclude("list", true);
    emitter.emitInclude("memory_resource", true);
    emitter.emitInclude("shared_mutex", true);
    emitter.emitInclude("span", true);
    emitter.emitInclude("string", true);
    emitter.emitInclude("string_view", true);
    emitter.emitInclude("unordered_map", true);
    emitter.emitInclude("vector", true);
    emitter.emitBlankLine();

    // Pointer types are interned dynamically, so only non-pointer primitives get compact ids.
    size_t primitiveCount = 0;
    for (const auto &type : types)
    {
        if (type.m_kind != DSL::Ast::TypeDef::TypeKind::Pointer)
        {
            ++primitiveCount;
        }
    }

    emitter.emitDocComment("Compact machine type identifiers for dense LUT indexing during legalization / ISel.");
    {
        auto enumScope = emitter.enterEnum("MirTypeCompactId", "uint8_t", true);
        emitter.emitLine("Invalid = 0,");

        for (const auto &type : types)
        {
            if (type.m_kind == DSL::Ast::TypeDef::TypeKind::Pointer)
            {
                continue;
            }
            emitter.emitLine("{} = {},", type.m_name, type.m_compactId);
        }

        emitter.emitLine("Custom = 255");
    }

    emitter.emitBlankLine();
    emitter.emitDocComment("Total number of machine-defined primitive types.");
    emitter.emitLine("constexpr size_t MachineTypeCount = {};", primitiveCount);
    emitter.emitBlankLine();

    emitter.emitDocComment("Class used to store the least minimum required types so everything else works.");
    {
        auto classScope = emitter.enterClass("MirTypeTable");
        emitter.emitLine("public:");
        emitter.emitLine("static constexpr uint8_t InvalidCompactId = 0;");
        emitter.emitLine("static constexpr uint8_t CustomCompactId = 255;");
        emitter.emitLine("static constexpr size_t MachineDefinedTypeCount = {};", primitiveCount);
        emitter.emitBlankLine();

        emitter.emitDocComment("Creates the type table with the given arena allocator.");
        emitter.emitLine("explicit MirTypeTable(std::pmr::memory_resource *globalArena, size_t pointerBitWidth = 64);");
        emitter.emitBlankLine();

        emitter.emitComment("Disable copies to safeguard our arena resource mappings");
        emitter.emitLine("MirTypeTable(const MirTypeTable &) = delete;");
        emitter.emitLine("MirTypeTable &operator=(const MirTypeTable &) = delete;");
        emitter.emitBlankLine();

        emitter.emitDocComment("Creates a unique base or compound type.");
        emitter.emitLine("MirType *create(MirTypeKind kind,");
        emitter.emitLine("                size_t totalSizeInBits,");
        emitter.emitLine("                size_t totalAlignmentInBits,");
        emitter.emitLine("                std::pmr::vector<MirType *> subTypes,");
        emitter.emitLine("                const std::string_view &name,");
        emitter.emitLine("                uint8_t compactId = CustomCompactId);");
        emitter.emitBlankLine();

        emitter.emitDocComment(
                "Creates a function type with the given parameters. Returns existing if previously created.");
        emitter.emitLine("MirType *getFuncType(MirType *returnType,");
        emitter.emitLine("                     const std::pmr::list<class MirRegister *> &parameters,");
        emitter.emitLine("                     const std::string_view &funcName);");
        emitter.emitBlankLine();

        emitter.emitDocComment("Interns pointer types. Guarantees that getPtr(T) always returns the exact same type "
                               "instance pointer.");
        emitter.emitLine("MirType *getPtr(MirType *srcType);");
        emitter.emitBlankLine();

        emitter.emitDocComment("Interns array types structurally based on size and base element composition.");
        emitter.emitLine("MirType *getArray(MirType *elementType, size_t elementCount);");
        emitter.emitBlankLine();

        emitter.emitDocComment("Interns struct/union aggregate types structurally by size, alignment, member types, and member offsets.");
        emitter.emitLine("MirType *getStruct(std::span<MirType *const> memberTypes,");
        emitter.emitLine("                   std::span<const size_t> memberOffsetsInBytes,");
        emitter.emitLine("                   size_t totalSizeInBytes,");
        emitter.emitLine("                   size_t maxAlignInBytes,");
        emitter.emitLine("                   std::string_view name = \"\");");
        emitter.emitBlankLine();

        emitter.emitDocComment("Returns the first floating-point type that can hold the given bit size.");
        emitter.emitLine("MirType *getFloatingTypeBySize(size_t sizeInBits) const;");
        emitter.emitBlankLine();

        emitter.emitDocComment("Returns the first integer type that can hold the given bit size.");
        emitter.emitLine("MirType *getIntegerTypeBySize(size_t sizeInBits) const;");
        emitter.emitBlankLine();

        emitter.emitDocComment(
                "Searches the table for the given ID and returns its type, if any. Returns nullptr if not created.");
        emitter.emitLine("MirType *getMirTypeById(size_t id) const;");
        emitter.emitBlankLine();

        emitter.emitDocComment(
                "Fast O(1) array lookup using dense compact machine type IDs for legalization and ISel tables.");
        emitter.emitLine("MirType *getTypeByCompactId(uint8_t compactId) const;");
        emitter.emitBlankLine();

        emitter.emitDocComment("Returns the target pointer width in bits.");
        emitter.emitLine("size_t getPointerBitWidth() const { return m_pointerBitWidth; }");
        emitter.emitBlankLine();

        emitter.emitDocComment("Returns the total number of unique types instantiated in this table.");
        emitter.emitLine("size_t getTypeCount() const;");
        emitter.emitBlankLine();

        emitter.emitComment("--- Built-in & Generated Type Accessors ---");
        for (const auto &type : types)
        {
            if (type.m_kind == DSL::Ast::TypeDef::TypeKind::Pointer)
            {
                continue;
            }
            emitter.emitLine("MirType *{}();", type.m_getterName);
        }
        emitter.emitBlankLine();

        emitter.emitDocComment(
                "Initializes the type table with the basic primitive types using the given pointer size.");
        emitter.emitLine("void initialize(size_t pointerBitWidth);");
        emitter.emitBlankLine();

        emitter.emitLine("private:");
        emitter.emitLine("size_t m_currentId{ 0 };");
        emitter.emitLine("size_t m_pointerBitWidth{ 64 };");
        emitter.emitBlankLine();

        emitter.emitComment("Built-in & Generated Primitives");
        for (const auto &type : types)
        {
            if (type.m_kind == DSL::Ast::TypeDef::TypeKind::Pointer)
            {
                continue;
            }
            emitter.emitLine("MirType *{}{{ nullptr }};", type.m_fieldName);
        }
        emitter.emitBlankLine();

        emitter.emitLine("MirType *createUnlocked(MirTypeKind kind,");
        emitter.emitLine("                        size_t totalSizeInBits,");
        emitter.emitLine("                        size_t totalAlignmentInBits,");
        emitter.emitLine("                        std::pmr::vector<MirType *> subTypes,");
        emitter.emitLine("                        const std::string_view &name,");
        emitter.emitLine("                        uint8_t compactId = CustomCompactId,");
        emitter.emitLine("                        std::pmr::vector<size_t> memberOffsetsInBytes = {});");
        emitter.emitBlankLine();

        emitter.emitLine("mutable std::shared_mutex m_mutex;");
        emitter.emitLine("std::pmr::monotonic_buffer_resource m_ownArena;");
        emitter.emitLine("std::pmr::memory_resource *m_arena;");
        emitter.emitBlankLine();

        emitter.emitComment("Dense lookup cache mapping compactId to primitive MirType instance");
        emitter.emitLine("std::array<MirType *, 256> m_compactIdToType{};");
        emitter.emitBlankLine();

        emitter.emitComment("High performance tracking hashes using PMR mapping blocks");
        emitter.emitLine("std::pmr::unordered_map<std::pmr::string, MirType *> m_typeNames;");
        emitter.emitLine("std::pmr::unordered_map<size_t, MirType *> m_idToType;");
        emitter.emitBlankLine();

        emitter.emitComment("Interning caches: maps base type to its unique pointer type representation");
        emitter.emitLine("std::pmr::unordered_map<MirType *, MirType *> m_pointerCache;");
        emitter.emitLine("std::pmr::unordered_map<std::pmr::string, MirType *> m_arrayCache;");
        emitter.emitLine("std::pmr::unordered_map<std::pmr::string, MirType *> m_funcCache;");
        emitter.emitLine("std::pmr::unordered_map<std::pmr::string, MirType *> m_structCache;");
    }

    emitter.emitBlankLine();
    emitter.emitIncludeGuardEnd("EZMIR_MIR_TYPE_TABLE_H");
}

// Emits the generated MirTypeTable method definitions and per-type accessor bodies.
void CppMirTypeTableGenerator::emitSource(CppSourceEmitter &emitter, const std::vector<TypeEntry> &types) const
{
    emitter.emitBanner("CppMirTypeTableGenerator");
    emitter.emitBlankLine();

    emitter.emitInclude("Type/MirTypeTable.h");
    emitter.emitInclude("Operand/MirOperands.h");
    emitter.emitInclude("mutex", true);
    emitter.emitBlankLine();

    emitter.emitLine("MirTypeTable::MirTypeTable(std::pmr::memory_resource *globalArena, size_t pointerBitWidth) :");
    emitter.indent();
    emitter.emitLine("m_pointerBitWidth(pointerBitWidth),");
    emitter.emitLine("m_ownArena(),");
    emitter.emitLine("m_arena(&m_ownArena),");
    emitter.emitLine("m_typeNames(&m_ownArena),");
    emitter.emitLine("m_idToType(&m_ownArena),");
    emitter.emitLine("m_pointerCache(&m_ownArena),");
    emitter.emitLine("m_arrayCache(&m_ownArena),");
    emitter.emitLine("m_funcCache(&m_ownArena),");
    emitter.emitLine("m_structCache(&m_ownArena)");
    emitter.dedent();
    {
        auto ctorScope = emitter.enterBlock();
        emitter.emitLine("(void)globalArena;");
        emitter.emitLine("m_compactIdToType.fill(nullptr);");
    }
    emitter.emitBlankLine();

    // Interns a type by name, reusing any previously created instance with the same name.
    emitter.emitLine("MirType *MirTypeTable::create(MirTypeKind kind,");
    emitter.emitLine("                              size_t totalSizeInBits,");
    emitter.emitLine("                              size_t totalAlignmentInBits,");
    emitter.emitLine("                              std::pmr::vector<MirType *> subTypes,");
    emitter.emitLine("                              const std::string_view &name,");
    emitter.emitLine("                              uint8_t compactId)");
    {
        auto fnScope = emitter.enterBlock();
        emitter.emitLine("std::unique_lock<std::shared_mutex> lock(m_mutex);");
        emitter.emitLine("return createUnlocked(kind, totalSizeInBits, totalAlignmentInBits, std::move(subTypes), name, compactId);");
    }
    emitter.emitBlankLine();

    emitter.emitLine("MirType *MirTypeTable::createUnlocked(MirTypeKind kind,");
    emitter.emitLine("                                      size_t totalSizeInBits,");
    emitter.emitLine("                                      size_t totalAlignmentInBits,");
    emitter.emitLine("                                      std::pmr::vector<MirType *> subTypes,");
    emitter.emitLine("                                      const std::string_view &name,");
    emitter.emitLine("                                      uint8_t compactId,");
    emitter.emitLine("                                      std::pmr::vector<size_t> memberOffsetsInBytes)");
    {
        auto fnScope = emitter.enterBlock();
        emitter.emitLine("if (name.empty())");
        {
            auto ifScope = emitter.enterBlock();
            emitter.emitLine("return nullptr;");
        }
        emitter.emitBlankLine();

        emitter.emitLine("std::pmr::string lookupName(name, m_arena);");
        emitter.emitLine("auto it = m_typeNames.find(lookupName);");
        emitter.emitLine("if (it != m_typeNames.end())");
        {
            auto ifScope = emitter.enterBlock();
            emitter.emitLine("return it->second;");
        }
        emitter.emitBlankLine();

        emitter.emitLine("size_t assignedId = ++m_currentId;");
        emitter.emitBlankLine();
        emitter.emitLine("std::pmr::polymorphic_allocator<MirType> alloc(m_arena);");
        emitter.emitLine("MirType *uniqueType = alloc.new_object<MirType>(kind,");
        emitter.emitLine("                                                this,");
        emitter.emitLine("                                                assignedId,");
        emitter.emitLine("                                                totalAlignmentInBits,");
        emitter.emitLine("                                                totalSizeInBits,");
        emitter.emitLine("                                                lookupName,");
        emitter.emitLine("                                                std::move(subTypes),");
        emitter.emitLine("                                                compactId,");
        emitter.emitLine("                                                std::move(memberOffsetsInBytes));");
        emitter.emitBlankLine();

        emitter.emitLine("m_typeNames[lookupName] = uniqueType;");
        emitter.emitLine("m_idToType[assignedId] = uniqueType;");
        emitter.emitBlankLine();

        emitter.emitLine("if (compactId != CustomCompactId && compactId != InvalidCompactId)");
        {
            auto ifScope = emitter.enterBlock();
            emitter.emitLine("m_compactIdToType[compactId] = uniqueType;");
        }
        emitter.emitBlankLine();

        emitter.emitLine("return uniqueType;");
    }
    emitter.emitBlankLine();

    // Function types are interned on a structural signature built from return and parameter names.
    emitter.emitLine("MirType *MirTypeTable::getFuncType(MirType *returnType,");
    emitter.emitLine("                                   const std::pmr::list<MirRegister *> &parameters,");
    emitter.emitLine("                                   const std::string_view &funcName)");
    {
        auto fnScope = emitter.enterBlock();
        emitter.emitLine("if (!returnType)");
        {
            auto ifScope = emitter.enterBlock();
            emitter.emitLine("return nullptr;");
        }
        emitter.emitBlankLine();

        emitter.emitLine("auto structuralSignature = returnType->getName();");
        emitter.emitLine("structuralSignature += \"(\";");
        emitter.emitLine("std::string idKey = std::format(\"{}(\", returnType->getId());");
        emitter.emitBlankLine();

        emitter.emitLine("char stackBuf[512];");
        emitter.emitLine("std::pmr::monotonic_buffer_resource localArena(stackBuf, sizeof(stackBuf));");
        emitter.emitLine("std::pmr::vector<MirType *> localSubTypes(&localArena);");
        emitter.emitLine("localSubTypes.reserve(parameters.size() + 1);");
        emitter.emitLine("localSubTypes.push_back(returnType);");
        emitter.emitBlankLine();

        emitter.emitLine("for (auto &param : parameters)");
        {
            auto forScope = emitter.enterBlock();
            emitter.emitLine("if (!param || !param->getMirType())");
            {
                auto ifScope = emitter.enterBlock();
                emitter.emitLine("continue;");
            }
            emitter.emitLine("MirType *paramType = param->getMirType();");
            emitter.emitLine("localSubTypes.push_back(paramType);");
            emitter.emitBlankLine();
            emitter.emitLine("if (localSubTypes.size() > 2)");
            {
                auto ifScope = emitter.enterBlock();
                emitter.emitLine("structuralSignature += \",\";");
                emitter.emitLine("idKey += \",\";");
            }
            emitter.emitLine("structuralSignature += paramType->getName();");
            emitter.emitLine("idKey += std::to_string(paramType->getId());");
        }
        emitter.emitLine("structuralSignature += \")\";");
        emitter.emitLine("idKey += \")\";");
        emitter.emitBlankLine();

        emitter.emitLine("std::pmr::string lookupKey(idKey, &localArena);");
        emitter.emitLine("{");
        emitter.indent();
        emitter.emitLine("std::shared_lock<std::shared_mutex> readLock(m_mutex);");
        emitter.emitLine("auto it = m_funcCache.find(lookupKey);");
        emitter.emitLine("if (it != m_funcCache.end())");
        emitter.emitLine("    return it->second;");
        emitter.dedent();
        emitter.emitLine("}");
        emitter.emitBlankLine();

        emitter.emitLine("std::unique_lock<std::shared_mutex> writeLock(m_mutex);");
        emitter.emitLine("auto it = m_funcCache.find(lookupKey);");
        emitter.emitLine("if (it != m_funcCache.end())");
        emitter.emitLine("    return it->second;");
        emitter.emitBlankLine();
        emitter.emitLine("size_t assignedId = ++m_currentId;");
        emitter.emitLine("std::pmr::string storedKey(idKey, m_arena);");
        emitter.emitLine("std::pmr::string storedName(structuralSignature, m_arena);");
        emitter.emitLine("std::pmr::vector<MirType *> subTypes(localSubTypes.begin(), localSubTypes.end(), m_arena);");
        emitter.emitLine("std::pmr::polymorphic_allocator<MirType> alloc(m_arena);");
        emitter.emitLine("MirType *funcType = alloc.new_object<MirType>(MirTypeKind::Function, this, assignedId, "
                         "m_pointerBitWidth, m_pointerBitWidth, std::move(storedName), std::move(subTypes), CustomCompactId);");
        emitter.emitLine("m_idToType[assignedId] = funcType;");
        emitter.emitLine("m_funcCache[std::move(storedKey)] = funcType;");
        emitter.emitLine("return funcType;");
    }
    emitter.emitBlankLine();

    // Pointer types are cached one-to-one per source type so the returned pointer is stable.
    emitter.emitLine("MirType *MirTypeTable::getPtr(MirType *srcType)");
    {
        auto fnScope = emitter.enterBlock();
        emitter.emitLine("if (!srcType)");
        {
            auto ifScope = emitter.enterBlock();
            emitter.emitLine("return nullptr;");
        }
        emitter.emitBlankLine();

        emitter.emitLine("{");
        emitter.indent();
        emitter.emitLine("std::shared_lock<std::shared_mutex> readLock(m_mutex);");
        emitter.emitLine("auto it = m_pointerCache.find(srcType);");
        emitter.emitLine("if (it != m_pointerCache.end())");
        emitter.emitLine("    return it->second;");
        emitter.dedent();
        emitter.emitLine("}");
        emitter.emitBlankLine();

        emitter.emitLine("std::unique_lock<std::shared_mutex> writeLock(m_mutex);");
        emitter.emitLine("auto it = m_pointerCache.find(srcType);");
        emitter.emitLine("if (it != m_pointerCache.end())");
        emitter.emitLine("    return it->second;");
        emitter.emitBlankLine();

        emitter.emitLine("size_t assignedId = ++m_currentId;");
        emitter.emitLine("std::pmr::vector<MirType *> childTarget({ srcType }, m_arena);");
        emitter.emitLine("std::string formattedName = std::format(\"{}*\", srcType->getName());");
        emitter.emitLine("std::pmr::string storedName(formattedName, m_arena);");
        emitter.emitLine("std::pmr::polymorphic_allocator<MirType> alloc(m_arena);");
        emitter.emitLine("MirType *newPointerType = alloc.new_object<MirType>(MirTypeKind::Pointer, this, assignedId, "
                         "m_pointerBitWidth, m_pointerBitWidth, std::move(storedName), std::move(childTarget), CustomCompactId);");
        emitter.emitLine("m_idToType[assignedId] = newPointerType;");
        emitter.emitLine("m_pointerCache[srcType] = newPointerType;");
        emitter.emitLine("return newPointerType;");
    }
    emitter.emitBlankLine();

    // Arrays are interned by a name of the form Element[N].
    emitter.emitLine("MirType *MirTypeTable::getArray(MirType *elementType, size_t elementCount)");
    {
        auto fnScope = emitter.enterBlock();
        emitter.emitLine("if (!elementType)");
        {
            auto ifScope = emitter.enterBlock();
            emitter.emitLine("return nullptr;");
        }
        emitter.emitBlankLine();

        emitter.emitLine("std::string idKey = std::format(\"{}[{}]\", elementType->getId(), elementCount);");
        emitter.emitLine("char stackBuf[256];");
        emitter.emitLine("std::pmr::monotonic_buffer_resource localArena(stackBuf, sizeof(stackBuf));");
        emitter.emitLine("std::pmr::string lookupKey(idKey, &localArena);");
        emitter.emitBlankLine();

        emitter.emitLine("{");
        emitter.indent();
        emitter.emitLine("std::shared_lock<std::shared_mutex> readLock(m_mutex);");
        emitter.emitLine("auto it = m_arrayCache.find(lookupKey);");
        emitter.emitLine("if (it != m_arrayCache.end())");
        emitter.emitLine("    return it->second;");
        emitter.dedent();
        emitter.emitLine("}");
        emitter.emitBlankLine();

        emitter.emitLine("std::unique_lock<std::shared_mutex> writeLock(m_mutex);");
        emitter.emitLine("auto it = m_arrayCache.find(lookupKey);");
        emitter.emitLine("if (it != m_arrayCache.end())");
        emitter.emitLine("    return it->second;");
        emitter.emitBlankLine();

        emitter.emitLine("size_t assignedId = ++m_currentId;");
        emitter.emitLine("size_t totalSizeInBits = elementType->getTotalSizeInBits() * elementCount;");
        emitter.emitLine("size_t alignmentInBits = elementType->getMaxAlignmentInBits();");
        emitter.emitLine("std::string arraySignature = std::format(\"{}[{}]\", elementType->getName(), elementCount);");
        emitter.emitLine("std::pmr::string storedKey(idKey, m_arena);");
        emitter.emitLine("std::pmr::string storedName(arraySignature, m_arena);");
        emitter.emitLine("std::pmr::vector<MirType *> childType({ elementType }, m_arena);");
        emitter.emitLine("std::pmr::polymorphic_allocator<MirType> alloc(m_arena);");
        emitter.emitLine("MirType *arrayType = alloc.new_object<MirType>(MirTypeKind::Array, this, assignedId, "
                         "alignmentInBits, totalSizeInBits, std::move(storedName), std::move(childType), CustomCompactId);");
        emitter.emitLine("m_idToType[assignedId] = arrayType;");
        emitter.emitLine("m_arrayCache[std::move(storedKey)] = arrayType;");
        emitter.emitLine("return arrayType;");
    }
    emitter.emitBlankLine();

    // Structs/unions are interned structurally by (totalSizeInBytes, maxAlignInBytes, memberTypes, memberOffsetsInBytes).
    emitter.emitLine("MirType *MirTypeTable::getStruct(std::span<MirType *const> memberTypes,");
    emitter.emitLine("                                 std::span<const size_t> memberOffsetsInBytes,");
    emitter.emitLine("                                 size_t totalSizeInBytes,");
    emitter.emitLine("                                 size_t maxAlignInBytes,");
    emitter.emitLine("                                 std::string_view name)");
    {
        auto fnScope = emitter.enterBlock();
        emitter.emitLine("if (memberTypes.size() != memberOffsetsInBytes.size())");
        {
            auto ifScope = emitter.enterBlock();
            emitter.emitLine("return nullptr;");
        }
        emitter.emitLine("for (MirType *mt : memberTypes)");
        {
            auto forScope = emitter.enterBlock();
            emitter.emitLine("if (!mt)");
            emitter.indent();
            emitter.emitLine("return nullptr;");
            emitter.dedent();
        }
        emitter.emitBlankLine();

        emitter.emitLine("std::string structuralKey = std::format(\"struct<sz={},al={}>{{{{\", totalSizeInBytes, maxAlignInBytes);");
        emitter.emitLine("for (size_t i = 0; i < memberTypes.size(); ++i)");
        {
            auto forScope = emitter.enterBlock();
            emitter.emitLine("if (i > 0)");
            emitter.indent();
            emitter.emitLine("structuralKey += \",\";");
            emitter.dedent();
            emitter.emitLine("structuralKey += std::format(\"{}@{}\", memberTypes[i]->getId(), memberOffsetsInBytes[i]);");
        }
        emitter.emitLine("structuralKey += \"}\";");
        emitter.emitBlankLine();

        emitter.emitLine("char stackBuf[512];");
        emitter.emitLine("std::pmr::monotonic_buffer_resource localArena(stackBuf, sizeof(stackBuf));");
        emitter.emitLine("std::pmr::string lookupKey(structuralKey, &localArena);");
        emitter.emitBlankLine();

        emitter.emitLine("{");
        emitter.indent();
        emitter.emitLine("std::shared_lock<std::shared_mutex> readLock(m_mutex);");
        emitter.emitLine("auto it = m_structCache.find(lookupKey);");
        emitter.emitLine("if (it != m_structCache.end())");
        emitter.emitLine("    return it->second;");
        emitter.dedent();
        emitter.emitLine("}");
        emitter.emitBlankLine();

        emitter.emitLine("std::unique_lock<std::shared_mutex> writeLock(m_mutex);");
        emitter.emitLine("auto it = m_structCache.find(lookupKey);");
        emitter.emitLine("if (it != m_structCache.end())");
        emitter.emitLine("    return it->second;");
        emitter.emitBlankLine();

        emitter.emitLine("std::string diagName;");
        emitter.emitLine("if (!name.empty())");
        {
            auto ifScope = emitter.enterBlock();
            emitter.emitLine("diagName = std::string(name);");
        }
        emitter.emitLine("else");
        {
            auto elseScope = emitter.enterBlock();
            emitter.emitLine("diagName = std::format(\"struct.{}.{}\", totalSizeInBytes, maxAlignInBytes);");
        }
        emitter.emitBlankLine();

        emitter.emitLine("size_t assignedId = ++m_currentId;");
        emitter.emitLine("std::pmr::string storedKey(structuralKey, m_arena);");
        emitter.emitLine("std::pmr::string storedName(diagName, m_arena);");
        emitter.emitLine("std::pmr::vector<MirType *> subTypes(memberTypes.begin(), memberTypes.end(), m_arena);");
        emitter.emitLine("std::pmr::vector<size_t> offsets(memberOffsetsInBytes.begin(), memberOffsetsInBytes.end(), m_arena);");
        emitter.emitLine("std::pmr::polymorphic_allocator<MirType> alloc(m_arena);");
        emitter.emitLine("MirType *structType = alloc.new_object<MirType>(MirTypeKind::Struct,");
        emitter.emitLine("                                                this,");
        emitter.emitLine("                                                assignedId,");
        emitter.emitLine("                                                maxAlignInBytes * 8,");
        emitter.emitLine("                                                totalSizeInBytes * 8,");
        emitter.emitLine("                                                std::move(storedName),");
        emitter.emitLine("                                                std::move(subTypes),");
        emitter.emitLine("                                                CustomCompactId,");
        emitter.emitLine("                                                std::move(offsets));");
        emitter.emitLine("m_idToType[assignedId] = structType;");
        emitter.emitLine("m_structCache[std::move(storedKey)] = structType;");
        emitter.emitLine("return structType;");
    }
    emitter.emitBlankLine();

    // Scans all types for the smallest floating type whose width is at least sizeInBits.
    emitter.emitLine("MirType *MirTypeTable::getFloatingTypeBySize(size_t sizeInBits) const");
    {
        auto fnScope = emitter.enterBlock();
        emitter.emitLine("std::shared_lock<std::shared_mutex> readLock(m_mutex);");
        emitter.emitLine("MirType *result = nullptr;");
        emitter.emitLine("for (auto &[id, type] : m_idToType)");
        {
            auto forScope = emitter.enterBlock();
            emitter.emitLine("if (type->getKind() != MirTypeKind::FloatingPoint)");
            emitter.indent();
            emitter.emitLine("continue;");
            emitter.dedent();
            emitter.emitBlankLine();

            emitter.emitLine("size_t typeSize = type->getTotalSizeInBits();");
            emitter.emitLine("if (typeSize >= sizeInBits)");
            {
                auto ifScope = emitter.enterBlock();
                emitter.emitLine("if (!result || typeSize < result->getTotalSizeInBits())");
                {
                    auto innerScope = emitter.enterBlock();
                    emitter.emitLine("result = type;");
                }
            }
        }
        emitter.emitLine("return result;");
    }
    emitter.emitBlankLine();

    // Scans all types for the smallest integer type whose width is at least sizeInBits.
    emitter.emitLine("MirType *MirTypeTable::getIntegerTypeBySize(size_t sizeInBits) const");
    {
        auto fnScope = emitter.enterBlock();
        emitter.emitLine("std::shared_lock<std::shared_mutex> readLock(m_mutex);");
        emitter.emitLine("MirType *result = nullptr;");
        emitter.emitLine("for (auto &[id, type] : m_idToType)");
        {
            auto forScope = emitter.enterBlock();
            emitter.emitLine("if (type->getKind() != MirTypeKind::Integer)");
            emitter.indent();
            emitter.emitLine("continue;");
            emitter.dedent();
            emitter.emitBlankLine();

            emitter.emitLine("size_t typeSize = type->getTotalSizeInBits();");
            emitter.emitLine("if (typeSize >= sizeInBits)");
            {
                auto ifScope = emitter.enterBlock();
                emitter.emitLine("if (!result || typeSize < result->getTotalSizeInBits())");
                {
                    auto innerScope = emitter.enterBlock();
                    emitter.emitLine("result = type;");
                }
            }
        }
        emitter.emitLine("return result;");
    }
    emitter.emitBlankLine();

    emitter.emitLine("MirType *MirTypeTable::getMirTypeById(size_t id) const");
    {
        auto fnScope = emitter.enterBlock();
        emitter.emitLine("std::shared_lock<std::shared_mutex> readLock(m_mutex);");
        emitter.emitLine("auto it = m_idToType.find(id);");
        emitter.emitLine("return (it != m_idToType.end()) ? it->second : nullptr;");
    }
    emitter.emitBlankLine();

    emitter.emitLine("MirType *MirTypeTable::getTypeByCompactId(uint8_t compactId) const");
    {
        auto fnScope = emitter.enterBlock();
        emitter.emitLine("return m_compactIdToType[compactId];");
    }
    emitter.emitBlankLine();

    emitter.emitLine("size_t MirTypeTable::getTypeCount() const");
    {
        auto fnScope = emitter.enterBlock();
        emitter.emitLine("std::shared_lock<std::shared_mutex> readLock(m_mutex);");
        emitter.emitLine("return m_idToType.size();");
    }
    emitter.emitBlankLine();

    for (const auto &type : types)
    {
        if (type.m_kind == DSL::Ast::TypeDef::TypeKind::Pointer)
        {
            continue;
        }
        emitter.emitLine("MirType *MirTypeTable::{}() {{ return {}; }}", type.m_getterName, type.m_fieldName);
    }
    emitter.emitBlankLine();

    // Materializes the declared primitive types into the table's fields.
    emitter.emitLine("void MirTypeTable::initialize(size_t pointerBitWidth)");
    {
        auto fnScope = emitter.enterBlock();
        emitter.emitLine("m_pointerBitWidth = pointerBitWidth;");
        for (const auto &type : types)
        {
            if (type.m_kind == DSL::Ast::TypeDef::TypeKind::Pointer)
            {
                continue;
            }
            emitter.emitLine("{} = create({}, {}, {}, {{}}, \"{}\", {});",
                             type.m_fieldName,
                             KindToEnumString(type.m_kind),
                             type.m_bitWidth,
                             type.m_alignment,
                             type.m_name,
                             static_cast<uint32_t>(type.m_compactId));
        }
    }
}

// Collects the type definitions and emits only the artifacts enabled by the working mode.
bool CppMirTypeTableGenerator::run()
{
    if (!beginGeneration(std::format("MirTypeTable in {}", m_outputPath.string())))
    {
        return false;
    }

    auto collectedTypes = collectTypes();
    auto paths = resolveHeaderAndSourcePaths("MirTypeTable");

    // The mode bitmask decides independently whether the header and/or source are written.
    if (m_mode & MirTypeTableGenWorkingMode::Header)
    {
        CppSourceEmitter headerEmitter;
        emitHeader(headerEmitter, collectedTypes);
        if (!writeOutput(paths.m_headerPath, headerEmitter.view()))
        {
            return false;
        }
    }

    if (m_mode & MirTypeTableGenWorkingMode::Source)
    {
        CppSourceEmitter sourceEmitter;
        emitSource(sourceEmitter, collectedTypes);
        if (!writeOutput(paths.m_sourcePath, sourceEmitter.view()))
        {
            return false;
        }
    }

    trace("Successfully generated {} type definitions", collectedTypes.size());
    return true;
}

// Convenience wrapper retained for callers that do not need to configure a generator object.
bool GenerateMirTypeTable(DiagnosticCollector *collector,
                          SymbolTable *table,
                          std::filesystem::path outPath,
                          MirTypeTableGenWorkingMode mode)
{
    CppMirTypeTableGenerator generator(collector, table, std::move(outPath), mode);
    return generator.run();
}

} // namespace CodeGenerators