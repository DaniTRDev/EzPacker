#ifndef EZPACKER_COFF_WRITER_H
#define EZPACKER_COFF_WRITER_H

#include "EzCodeEmitterCommon.h"
#include "CodeSection.h"
#include "ObjectFormat/IObjectWriter.h"
#include "ObjectFormat/ObjectSymbol.h"
#include <functional>
#include <vector>

namespace EzCodeEmitter::ObjectFormat
{

/**
 * Standard PE/COFF Relocatable Object File Writer (.obj).
 * Emits complete, standard AMD64 COFF object files compliant with
 * Microsoft Portable Executable and Common Object File Format Specification,
 * containing valid IMAGE_FILE_HEADER, IMAGE_SECTION_HEADERs, relocation tables,
 * COFF symbol table, and string table.
 */
class CoffWriter : public IObjectWriter
{
  public:
    CoffWriter() = default;
    ~CoffWriter() override = default;

    /**
     * Adds an exported or internal symbol.
     */
    void addSymbol(const ObjectSymbol &sym) override;

    /**
     * Adds a relocation entry.
     */
    void addRelocation(const ObjectRelocEntry &reloc) override;

    /**
     * Registers an extra raw section (e.g., debug info section) to be emitted alongside standard sections.
     */
    void addExtraSection(const ExtraObjectSection &section) override;

    /**
     * Generates a relocatable PE/COFF object file byte stream from the provided code sections.
     */
    std::vector<uint8_t> write(const std::pmr::unordered_map<SectionType, CodeSection *> &sections) override;

    /**
     * Clears all registered symbols, relocations, and extra sections.
     */
    void clear() override;

    using RelocMapper = std::function<uint16_t(TargetCodeRelocationType)>;

    /**
     * Sets the COFF machine architecture (e.g. 0x8664 for IMAGE_FILE_MACHINE_AMD64).
     */
    void setMachine(uint16_t machine) noexcept { m_machine = machine; }

    /**
     * Returns the configured COFF machine architecture.
     */
    uint16_t getMachine() const noexcept { return m_machine; }

    /**
     * Sets a target-supplied relocation type mapper.
     */
    void setRelocMapper(RelocMapper mapper) { m_relocMapper = std::move(mapper); }

  private:
    std::vector<ObjectSymbol> m_symbols;           ///< Symbols to materialize in the COFF symbol table.
    std::vector<ObjectRelocEntry> m_relocs;        ///< Relocations to materialize per section.
    std::vector<ExtraObjectSection> m_extraSections; ///< Extra raw sections (e.g., CodeView debug sections).
    uint16_t m_machine{ 0x8664 };                  ///< COFF machine architecture (default: IMAGE_FILE_MACHINE_AMD64).
    RelocMapper m_relocMapper;                     ///< Optional target-supplied relocation mapper.
};

} // namespace EzCodeEmitter::ObjectFormat

#endif // EZPACKER_COFF_WRITER_H
