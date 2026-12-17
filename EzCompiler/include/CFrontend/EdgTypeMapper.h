#ifndef EZCOMPILER_CFRONTEND_EDGTYPEMAPPER_H
#define EZCOMPILER_CFRONTEND_EDGTYPEMAPPER_H

#include <unordered_map>

class MirType;
class MirTypeTable;
namespace edg
{
struct a_type;
}

namespace EzCompiler::CFrontend
{

/**
 * Maps EDG `a_type *` entries (after IL lowering) to EzMir `MirType *` entries.
 */
class EdgTypeMapper
{
  public:
    explicit EdgTypeMapper(MirTypeTable *typeTable);

    MirType *mapType(const edg::a_type *ty);
    MirType *mapFunctionType(const edg::a_type *ty);

  private:
    MirTypeTable *m_typeTable = nullptr;
    std::unordered_map<const edg::a_type *, MirType *> m_cache;
};

} // namespace EzCompiler::CFrontend

#endif // EZCOMPILER_CFRONTEND_EDGTYPEMAPPER_H
