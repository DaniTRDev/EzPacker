#include "CFrontend/EdgTypeMapper.h"
#include "Type/MirTypeTable.h"

// EDG headers (isolated to this .cpp)
#include "fe_common.h"

#include <string>
#include <unordered_set>
#include <vector>

using namespace edg;

namespace EzCompiler::CFrontend
{

namespace
{

MirType *mapTypeImpl(MirTypeTable *tt,
                     const a_type *ty,
                     std::unordered_set<const a_type *> &visited,
                     std::unordered_map<const a_type *, MirType *> &cache)
{
    if (!ty || !tt)
    {
        return tt ? tt->i32() : nullptr;
    }

    ty = skip_typerefs(const_cast<a_type *>(ty));
    if (!ty)
    {
        return tt->_void();
    }

    if (auto it = cache.find(ty); it != cache.end())
    {
        return it->second;
    }

    MirType *result = nullptr;
    switch (ty->kind)
    {
        case tk_void:
            result = tt->_void();
            break;

        case tk_integer:
        {
            const a_targ_size_t sz = ty->size;
            if (ty->variant.integer.bool_type != FALSE)
            {
                result = tt->i1();
            }
            else if (sz == 1)
            {
                result = tt->i8();
            }
            else if (sz == 2)
            {
                result = tt->i16();
            }
            else if (sz == 4)
            {
                result = tt->i32();
            }
            else if (sz == 8)
            {
                result = tt->i64();
            }
            else if (sz == 16)
            {
                result = tt->i128();
            }
            else
            {
                result = tt->i64();
            }
            break;
        }

        case tk_float:
            if (ty->variant.float_kind == fk_float)
            {
                result = tt->f32();
            }
            else
            {
                result = tt->f64();
            }
            break;

        case tk_pointer:
        {
            const a_type *pointeeTy = skip_typerefs(ty->variant.pointer.type);
            if (!visited.empty() && pointeeTy &&
                (pointeeTy->kind == tk_struct || pointeeTy->kind == tk_union || pointeeTy->kind == tk_class))
            {
                return tt->getPtr(tt->_void());
            }
            MirType *pointee = mapTypeImpl(tt, pointeeTy, visited, cache);
            if (!pointee)
            {
                pointee = tt->_void();
            }
            result = tt->getPtr(pointee);
            break;
        }

        case tk_array:
        {
            MirType *elem = mapTypeImpl(tt, ty->variant.array.element_type, visited, cache);
            if (!elem || elem == tt->_void())
            {
                elem = tt->i8();
            }
            const size_t count = ty->variant.array.variant.number_of_elements > 0
                                         ? static_cast<size_t>(ty->variant.array.variant.number_of_elements)
                                         : 1;
            result = tt->getArray(elem, count);
            break;
        }

        case tk_struct:
        case tk_union:
        case tk_class:
        {
            if (visited.contains(ty))
            {
                return tt->_void();
            }

            visited.insert(ty);
            std::vector<MirType *> memberTypes;
            std::vector<size_t> memberOffsets;
            if (ty->variant.class_struct_union.field_list != nullptr)
            {
                for (a_field_ptr f = ty->variant.class_struct_union.field_list; f != nullptr; f = f->next)
                {
                    MirType *fTy = mapTypeImpl(tt, f->type, visited, cache);
                    if (!fTy || fTy == tt->_void())
                    {
                        fTy = tt->i8();
                    }
                    memberTypes.push_back(fTy);
                    memberOffsets.push_back(static_cast<size_t>(f->offset));
                }
            }
            visited.erase(ty);

            std::string name;
            if (ty->source_corresp.name && ty->source_corresp.name[0] != '\0')
            {
                name = std::string(ty->source_corresp.name);
            }
            const size_t totalSize = ty->size > 0 ? static_cast<size_t>(ty->size) : 0;
            const size_t align = ty->alignment > 0 ? static_cast<size_t>(ty->alignment) : 1;
            result = tt->getStruct(memberTypes, memberOffsets, totalSize, align, name);
            break;
        }

        case tk_routine:
            result = tt->getPtr(tt->_void());
            break;

        default:
            result = tt->i64();
            break;
    }

    cache[ty] = result;
    return result;
}

} // namespace

EdgTypeMapper::EdgTypeMapper(MirTypeTable *typeTable) :
    m_typeTable(typeTable)
{
}

MirType *EdgTypeMapper::mapType(const a_type *ty)
{
    std::unordered_set<const a_type *> visited;
    return mapTypeImpl(m_typeTable, ty, visited, m_cache);
}

MirType *EdgTypeMapper::mapFunctionType(const a_type *ty)
{
    return mapType(ty);
}

} // namespace EzCompiler::CFrontend
