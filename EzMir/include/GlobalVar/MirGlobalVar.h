#ifndef EZMIR_MIR_GLOBAL_VAR_H
#define EZMIR_MIR_GLOBAL_VAR_H

#include "EzMirCommon.h"
#include <string>
#include <vector>

struct MirGlobalRelocation
{
    size_t m_offset{ 0 };
    std::string m_symbolName;
    int64_t m_addend{ 0 };
};

/**
 * Represents a global variable in MIR.
 * The variable's MirType is always a pointer type pointing to the underlying data type,
 * reflecting memory-location semantics in MIR.
 */
class MirGlobalVar
{
  public:
    /**
     * Constructs a global variable descriptor with constness, ID, linkage, pointer type, initializer operand,
     * source reference, and symbol name.
     */
    MirGlobalVar(bool constant,
                 MirId id,
                 MirLinkage linkage,
                 class MirType *type,
                 class MirOperand *initializer,
                 class SourceReference *sourceRef,
                 std::pmr::string name);

    /**
     * Checks if this global variable is read-only (constant).
     */
    bool isConstant() const;

    /**
     * Sets whether the global variable is constant (read-only).
     */
    void setConstant(bool constant);

    /**
     * Retrieves the unique identifier of this global variable.
     */
    MirId getId() const;

    /**
     * Retrieves the symbol linkage and visibility specification.
     */
    MirLinkage getLinkage() const;

    /**
     * Sets the symbol linkage and visibility specification.
     */
    void setLinkage(MirLinkage linkage);

    /**
     * Retrieves the pointer type associated with this global variable.
     */
    MirType *getType() const;

    /**
     * Retrieves the constant initializer operand (e.g., MirInteger, MirFloat, or MirConstantArray), if any.
     */
    class MirOperand *getInitializer() const;

    /**
     * Sets the constant initializer operand.
     */
    void setInitializer(class MirOperand *initializer);

    /**
     * Retrieves the source code reference associated with this global definition.
     */
    class SourceReference *getSourceRef() const;

    /**
     * Retrieves the symbolic name of the global variable.
     */
    const std::pmr::string &getName() const;

    /**
     * Checks if this global variable is an external declaration (defined elsewhere).
     */
    bool isDeclaration() const;

    /**
     * Sets whether this global variable is an external declaration.
     */
    void setIsDeclaration(bool isDecl);

    void addRelocation(size_t offset, std::string symbolName, int64_t addend = 0)
    {
        m_relocations.push_back({ offset, std::move(symbolName), addend });
    }

    const std::vector<MirGlobalRelocation> &getRelocations() const { return m_relocations; }

    bool hasRelocations() const { return !m_relocations.empty(); }

    void setRawBytes(std::vector<uint8_t> bytes) { m_rawBytes = std::move(bytes); }

    bool hasRawBytes() const { return !m_rawBytes.empty(); }

    const std::vector<uint8_t> &getRawBytes() const { return m_rawBytes; }

  private:
    /**
     * Indicates whether the global variable is an external declaration without local storage.
     */
    bool m_isDeclaration = false;

    /**
     * Indicates whether the global variable is immutable/read-only.
     */
    bool m_constant;

    /**
     * Unique MIR identifier for this global variable.
     */
    MirId m_id;

    /**
     * Linkage visibility of the symbol.
     */
    MirLinkage m_linkage;

    /**
     * Pointer type referring to the value type of the global variable.
     */
    class MirType *m_type;

    /**
     * Initializer expression operand (restricted to constant values).
     */
    class MirOperand *m_initializer;

    std::vector<uint8_t> m_rawBytes;

    /**
     * Source location reference for diagnostics.
     */
    class SourceReference *m_sourceRef;

    /**
     * Identifier name of the global variable in the symbol table.
     */
    std::pmr::string m_name;
    std::vector<MirGlobalRelocation> m_relocations;
};

#endif // EZMIR_MIR_GLOBAL_VAR_H