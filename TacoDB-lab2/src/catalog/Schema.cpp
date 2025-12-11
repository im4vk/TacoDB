// src/catalog/Schema.cpp
#include "catalog/Schema.h"

#include "catalog/CatCache.h"
#include "catalog/BootstrapCatCache.h"
#include "catalog/systables.h"
#include "utils/builtin_funcs.h"

namespace taco {

static void inline
copy_bytes(bool passbyref, int16_t len, const char *src, char *tgt) {
    if (passbyref) {
        memcpy(tgt, src, len);
    } else {
        switch (len) {
        case 1:
            *(uint8_t*) tgt = *(const uint8_t*) src;
            break;
        case 2:
            *(uint16_t*) tgt = *(const uint16_t*) src;
            break;
        case 4:
            *(uint32_t*) tgt = *(const uint32_t*) src;
            break;
        default:
            *(uint64_t*) tgt = *(const uint64_t*) src;
        }
    }
}

Schema::Schema(const std::vector<Oid> &typid,
               const std::vector<uint64_t> &typparam,
               const std::vector<bool> &nullable,
               std::vector<std::string> field_names):
    m_type_info_collected(false),
    m_layout_computed(false),
    m_field(typid.empty() ? 1 : typid.size()),
    m_field_names(std::move(field_names)) {

    ASSERT(!typid.empty() && ((FieldId) typid.size()) <= MaxNumRegularFieldId);
    ASSERT(typid.size() == typparam.size());
    ASSERT(typid.size() == nullable.size());
    ASSERT(m_field_names.empty() ||
           typid.size() == m_field_names.size());

    for (FieldId i = 0; i < (FieldId) typid.size(); ++i) {
        m_field[i].m_typid = typid[i];
        m_field[i].m_typparam = typparam[i];
        m_field[i].m_nullbit_id = nullable[i] ? 0 : -1;
        m_field[i].m_offset = 0;
    }
}

Schema::Schema(const std::vector<FieldInfo>& fields,
               const std::vector<std::string>& field_names):
    m_type_info_collected(false),
    m_layout_computed(false),
    m_field(std::move(fields)),
    m_field_names(std::move(field_names)) {}

Schema*
Schema::Create(const std::vector<Oid> &typid,
               const std::vector<uint64_t> &typparam,
               const std::vector<bool> &nullable) {

    if (typid.empty() ||
        typid.size() != typparam.size() ||
        typid.size() != nullable.size()) {
        return nullptr;
    }
    return new Schema(typid, typparam, nullable, {});
}

Schema*
Schema::Combine(const Schema* left, const Schema* right) {
    std::vector<FieldInfo> fields;
    fields.reserve(left->m_field.size() + right->m_field.size());
    fields.insert(fields.end(), left->m_field.begin(), left->m_field.end());
    fields.insert(fields.end(), right->m_field.begin(), right->m_field.end());

    std::vector<std::string> field_names;
    field_names.reserve(left->m_field_names.size() + right->m_field_names.size());
    field_names.insert(field_names.end(),
                       left->m_field_names.begin(),
                       left->m_field_names.end());
    field_names.insert(field_names.end(),
                       right->m_field_names.begin(),
                       right->m_field_names.end());

    return new Schema(fields, field_names);
}

bool
Schema::Identical(const Schema* left, const Schema* right) {
    if (left->m_field.size() != right->m_field.size()) {
        return false;
    }
    for (size_t i = 0; i < left->m_field.size(); ++i) {
        if (left->m_field[i].m_typid != right->m_field[i].m_typid)
            return false;
        else if (left->m_field[i].m_typparam != right->m_field[i].m_typparam)
            return false;
        else if ((left->m_field[i].m_nullbit_id >= 0
                  && right->m_field[i].m_nullbit_id < 0) ||
                 (left->m_field[i].m_nullbit_id < 0
                  && right->m_field[i].m_nullbit_id >= 0))
            return false;
    }
    return true;
}

bool
Schema::Compatible(const Schema* left, const Schema* right) {
    if (left->m_field.size() != right->m_field.size()) {
        return false;
    }
    for (size_t i = 0; i < left->m_field.size(); ++i) {
        if (left->m_field[i].m_typid != right->m_field[i].m_typid)
            return false;
        else if (left->m_field[i].m_nullbit_id < 0
                 && right->m_field[i].m_nullbit_id >= 0)
            return false;
    }
    return true;
}

Schema*
Schema::Create(const std::vector<Oid> &typid,
               const std::vector<uint64_t> &typparam,
               const std::vector<bool> &nullable,
               std::vector<std::string> field_names) {

    if (typid.empty() ||
        typid.size() != typparam.size() ||
        typid.size() != nullable.size() ||
        (!field_names.empty() && typid.size() != field_names.size())) {
        return nullptr;
    }
    return new Schema(typid, typparam, nullable, std::move(field_names));
}


template<class CCache>
void
Schema::ComputeLayoutImpl(CCache *catcache, bool cache_typinfo_only) {
    FieldOffset off = 0;
    FieldId num_fields = GetNumFields();
    FieldId num_nonnullable_fixedlen_fields = 0;
    FieldId num_nullable_fixedlen_fields = 0;
    FieldId num_varlen_fields = 0;
    FieldId num_nullable_fields = 0;
    FieldId num_nullable_varlen_fields = 0;

    if (!cache_typinfo_only) {
        m_field_reorder_idx.resize(num_fields);
    }

    // 1. Computes the offsets and reorder index of non-nullable fixed-len
    // fields. Also caches the typlen, type alignment and m_offset values for
    // all other fields. We also compute the number of fields in each section
    // here.
    for (FieldId i = 0; i < num_fields; ++i) {
        Oid typid = m_field[i].m_typid;
        // Must use auto to declare the type here:
        // BootstrapCatCache returns const SysTable_Type* while the regular
        // catalog cache returns std::shared_ptr<const SysTable_Type>.
        auto typ = catcache->FindType(typid);
        m_field[i].m_typlen = typ->typlen();
        m_field[i].m_typalign = typ->typalign();

        if (!typ->typisvarlen() && typ->typlenfunc() != InvalidOid) {
            // Need to calculate the type length for those fixed-length types
            // with type parameters. If the type parameter is invalid, this may
            // return -1 which is treated the same as variable-length below.
            FunctionInfo f = FindBuiltinFunction(typ->typlenfunc());

            Datum arg1 = Datum::From(m_field[i].m_typparam);
            Datum res = FunctionCall(f, arg1);
            ASSERT(!res.isnull());
            m_field[i].m_typlen = res.GetInt16();
        }

        if (typ->typisvarlen() || m_field[i].m_typlen == -1) {

            // Variable-length field:
            // The typlen of a varlen field must be -1 in the catalog, but let's
            // ensure that happens even if someone messes up with the catalog.
            // We need this to differentiate between varlen fields and nullable
            // fixed-len fields.
            if (m_field[i].m_typlen != -1)
                m_field[i].m_typlen = -1;

            // variable-length field must be passed by reference
            ASSERT(typ->typbyref());
            m_field[i].m_typbyref = true;

            if (!cache_typinfo_only) {
                // assign the index into the varlen end
                // array. The offset value is -m_offset + 1, so make sure we
                // increment the num_varlen_fields before assigning the index.
                ++num_varlen_fields;
                m_field[i].m_offset = -num_varlen_fields;

                if (m_field[i].m_nullbit_id >= 0) {
                    ++num_nullable_varlen_fields;
                }
            }
        } else {
            m_field[i].m_typbyref = typ->typbyref();

            // Need to calculate the type length for those with type parameters
            if (typ->typlenfunc() != InvalidOid) {
                ASSERT(m_field[i].m_typlen >= 0);
            } else {
                // pass-by-value types must a length of 1, 2, 4 or 8 currently
                ASSERT(m_field[i].m_typlen <= 8 &&
                        ((m_field[i].m_typlen - 1) & m_field[i].m_typlen) == 0);
            }

            if (!cache_typinfo_only) {
                if (m_field[i].m_nullbit_id >= 0) {
                    // nullable fixed-length field
                    ++num_nullable_fixedlen_fields;
                    m_field[i].m_offset = -num_nullable_fixedlen_fields;
                } else {
                    // non-nullable fixed-length field
                    // This is the only case where we can directly compute a fixed
                    // offset.
                    uint8_t align = typ->typalign();
                    // check for overflow after alignment
                    RETURN_IF((off = TYPEALIGN(align, off)) < 0);
                    m_field[i].m_offset = off;
                    RETURN_IF(!AddWithCheck(off, m_field[i].m_typlen));

                    m_field_reorder_idx[num_nonnullable_fixedlen_fields] = i;
                    ++num_nonnullable_fixedlen_fields;
                }
            }
        }
    }

    m_type_info_collected = true;
    if (cache_typinfo_only) {
        return ;
    }

    m_num_nonnullable_fixedlen_fields = num_nonnullable_fixedlen_fields;
    m_num_nullable_fixedlen_fields = num_nullable_fixedlen_fields;
    m_num_varlen_fields = num_varlen_fields;

    if (num_nonnullable_fixedlen_fields == num_fields) {
        // fast path for a schema with all non-nullable fixed-length fields
        RETURN_IF(MAXALIGN(off) < 0);
        off = MAXALIGN(off);
        m_null_bitmap_begin = off;
        m_varlen_end_array_begin = off;
        m_varlen_payload_begin = off;
        m_has_only_nonnullable_fixedlen_fields = true;
        m_layout_computed = true;
        return ;
    }

    m_has_only_nonnullable_fixedlen_fields = false;
    m_null_bitmap_begin = off;

    // 2. Assign the remaining of the reorder indexes, and the null bit id.
    // Also computes the number of nullable fields.
    //
    // The null bits follow the original order of the fields rather than
    // the order the fields are laid out in the record layout. For example,
    // suppose Field 2 and 3 are nullable variable-length fields, while Field 0
    // is a nullable fixed-length field. Then the order in the bitmap
    // is 0, 2, 3.
    for (FieldId i = 0; i < num_fields; ++i) {
        if (m_field[i].m_typlen == -1) {
            // variable-len field
            FieldId field_seqno = num_nonnullable_fixedlen_fields +
                (-m_field[i].m_offset - 1);
            m_field_reorder_idx[field_seqno] = i;

        } else {
            if (m_field[i].m_nullbit_id >= 0) {
                // nullable fixed-len field
                // They follow the non-nullable fixed-len fields in order.
                FieldId field_seqno = num_nonnullable_fixedlen_fields +
                    num_varlen_fields + (-m_field[i].m_offset - 1);
                m_field_reorder_idx[field_seqno] = i;
            }
        }
        if (m_field[i].m_nullbit_id >= 0) {
            m_field[i].m_nullbit_id = num_nullable_fields;
            ++num_nullable_fields;
        }
    }

    // 3. Compute the null bitmap's size.  The number of bytes needed for the
    // null bitmap is ceil(num_nullable_fields / 8). No need to MAXALIGN the
    // offset here. We'll do that below.
    m_null_bitmap_begin = off;
    RETURN_IF(!AddWithCheck(off, (num_nullable_fields + 7) >> 3));

    // 4. Compute the offset to the varlen end array and the beginning
    // of the varlen payload.
    RETURN_IF((off = TYPEALIGN(sizeof(FieldOffset), off)) < 0);
    m_varlen_end_array_begin = off;
    RETURN_IF(!AddWithCheck(off,
                            sizeof(FieldOffset) * num_varlen_fields));
    m_varlen_payload_begin = off;

    m_layout_computed = true;
}

void
Schema::ComputeLayout() {
    ComputeLayoutImpl(g_db->catcache(), false);
}

void
Schema::ComputeLayout(BootstrapCatCache *catcache) {
    ComputeLayoutImpl(catcache, false);
}

void
Schema::CollectTypeInfo() {
    ComputeLayoutImpl(g_db->catcache(), true);
}

std::pair<FieldOffset, FieldOffset>
Schema::GetOffsetAndLength(
    FieldId field_id,
    const char *payload) const {
    EnsureLayoutComputed();

    const auto &field = m_field[field_id];

    // Case 1: Non-nullable fixed-length field (m_offset >= 0)
    if (field.m_offset >= 0) {
        return {field.m_offset, field.m_typlen};
    }

    // Get the real index from m_offset
    FieldId field_idx = -field.m_offset - 1;

    // Case 2: Variable-length field (identified by typlen == -1)
    if (field.m_typlen == -1) {
        // Get the array of end offsets for varlen fields
        const FieldOffset* varlen_ends = reinterpret_cast<const FieldOffset*>(
            payload + m_varlen_end_array_begin);
        
        // Calculate start offset
        FieldOffset start = (field_idx == 0) ? 
            m_varlen_payload_begin : varlen_ends[field_idx - 1];
        
        // Get end offset from array 
        FieldOffset end = varlen_ends[field_idx];
        
        // Align start according to field alignment requirement
        start = TYPEALIGN(field.m_typalign, start);
        
        return {start, end - start};
    }
    
    // Case 3: Nullable fixed-length field
    // Convert to index within nullable fixed-length section (0-based)
    // For nullable fixed-len fields, (-m_offset - 1) is their sequence in that section.

    // Determine the starting offset: end of the varlen payload region.
    // If there are no varlen fields, start from m_varlen_payload_begin.
    FieldOffset offset;
    if (m_num_varlen_fields == 0) {
        offset = m_varlen_payload_begin;
    } else {
        const FieldOffset* varlen_ends = reinterpret_cast<const FieldOffset*>(
            payload + m_varlen_end_array_begin);
        offset = varlen_ends[m_num_varlen_fields - 1];
    }

    // Advance through nullable fixed-length fields in layout order, honoring
    // nullness (null fields occupy no space and cause no alignment adjustments).
    for (FieldId i = 0; i <= field_idx; i++) {
        // Find the field that occupies position i in the nullable fixed section
        FieldId target_field_id = InvalidFieldId;
        for (FieldId j = 0; j < GetNumFields(); j++) {
            if (m_field[j].m_offset < 0 &&
                m_field[j].m_typlen != -1 &&
                (-m_field[j].m_offset - 1) == i) {
                target_field_id = j;
                break;
            }
        }

        ASSERT(target_field_id != InvalidFieldId);
        const auto& target_field = m_field[target_field_id];

        if (i == field_idx) {
            // For the target field, return its aligned position and length
            FieldOffset aligned = TYPEALIGN(target_field.m_typalign, offset);
            return {aligned, target_field.m_typlen};
        }

        // For previous fields, skip if null; otherwise align and add length
        if (!FieldIsNull(target_field_id, payload)) {
            offset = TYPEALIGN(target_field.m_typalign, offset);
            offset += target_field.m_typlen;
        }
    }
    
    // Should never reach here
    ASSERT(false);
    return {0, 0};
}

FieldOffset
Schema::WritePayloadToBuffer(const std::vector<Datum> &data,
                             maxaligned_char_buf &buf) const {
    return WritePayloadToBufferImpl(data, buf);
}

FieldOffset
Schema::WritePayloadToBuffer(const std::vector<DatumRef> &data,
                             maxaligned_char_buf &buf) const {
    return WritePayloadToBufferImpl(data, buf);
}

FieldOffset
Schema::WritePayloadToBuffer(const std::vector<NullableDatumRef> &data,
                             maxaligned_char_buf &buf) const {
    return WritePayloadToBufferImpl(data, buf);
}

template<class SomeDatum>
FieldOffset
Schema::WritePayloadToBufferImpl(const std::vector<SomeDatum> &data,
                                 maxaligned_char_buf &buf) const {
    if (buf.size() >= (size_t) std::numeric_limits<FieldOffset>::max()) {
        return -1;
    }
    FieldOffset init_len = (FieldOffset) buf.size();
    init_len = MAXALIGN(init_len);
    RETURN_IF(init_len < 0, -1);
    RETURN_IF(init_len + m_varlen_payload_begin < 0, -1);
    // XXX avoid frequent allocations with small payload sizes, this
    // probably shouldn't be a fixed capacity though.
    buf.reserve(64);
    buf.resize(init_len + m_varlen_payload_begin);

    // This does not need to be computed until we reach the varlen payload,
    // where the buffer may be reallocated.
    FieldOffset off = m_varlen_payload_begin;
    char *payload_begin = buf.data() + init_len;
    for (FieldId field_id : m_field_reorder_idx) {
        FieldOffset field_len;

        const char *field_bytes;

        if (m_field[field_id].m_offset >= 0) {
            // non-nullable fixed-len field
            if (data[field_id].isnull()) {
                LOG(kError, "NULL value passed to non-null field "
                            FIELDID_FORMAT, field_id);
            }
            field_len = m_field[field_id].m_typlen;
            if (m_field[field_id].m_typbyref) {
                // pass by reference
                field_bytes = data[field_id].GetVarlenBytes();
                copy_bytes(true, field_len, data[field_id].GetVarlenBytes(),
                           payload_begin + m_field[field_id].m_offset);
            } else {
                // pass by value
                field_bytes = data[field_id].GetFixedlenBytes();
                copy_bytes(false, field_len, data[field_id].GetFixedlenBytes(),
                           payload_begin + m_field[field_id].m_offset);
            }
        } else {
            // set null bit if necessary
            if (data[field_id].isnull()) {
                char *null_bitmap = payload_begin + m_null_bitmap_begin;
                null_bitmap[m_field[field_id].m_nullbit_id >> 3] |=
                    1 << (m_field[field_id].m_nullbit_id & 7);

                // set the record end offset for a varlen field
                if (m_field[field_id].m_typlen == -1) {
                    FieldOffset *varlen_end_array = (FieldOffset *)(
                        payload_begin + m_varlen_end_array_begin);
                    varlen_end_array[-m_field[field_id].m_offset - 1] = off;
                }
                // nothing to do for a nullable fixed-len field
                continue;
            }

            // It's non-null. First, align the offset.
            FieldOffset newoff = TYPEALIGN(m_field[field_id].m_typalign,
                                           off);
            RETURN_IF(init_len + newoff < 0, -1);

            // non-null datum, continue with copying the content below
            if (m_field[field_id].m_typlen == -1) {
                // variable-len field
                field_len = (FieldOffset) data[field_id].GetVarlenSize();
                field_bytes = data[field_id].GetVarlenBytes();

                // update the varlen end array
                FieldOffset *varlen_end_array = (FieldOffset *) (
                    payload_begin + m_varlen_end_array_begin);
                varlen_end_array[-m_field[field_id].m_offset - 1] =
                    newoff + field_len;
            } else {
                // nullable fixed-len field
                field_len = m_field[field_id].m_typlen;
                if (m_field[field_id].m_typbyref) {
                    // pass by reference
                    field_bytes = data[field_id].GetVarlenBytes();
                } else {
                    // pass by value
                    field_bytes = data[field_id].GetFixedlenBytes();
                }
            }
            RETURN_IF(init_len + newoff + field_len < 0, -1);

            ASSERT(off + init_len == (FieldOffset) buf.size());
            buf.resize(newoff + field_len + init_len);
            // the buffer may be reallocated, so recompute the
            // payload_begin
            payload_begin = buf.data() + init_len;
            copy_bytes(m_field[field_id].m_typbyref,
                       field_len, field_bytes,
                       payload_begin + newoff);
            off = newoff + field_len;
        }
    }

    ASSERT(off + init_len == (FieldOffset) buf.size());
    off = MAXALIGN(off);
    RETURN_IF(init_len + off < 0, -1);
    if (off + init_len > (FieldOffset) buf.size()) {
        buf.resize(off + init_len);
    }
    return off;
}


bool
Schema::FieldIsNull(FieldId field_id, const char *payload) const {
    EnsureLayoutComputed();
    
    const auto &field = m_field[field_id];
    
    // Non-nullable field - always return false
    if (field.m_nullbit_id < 0) {
        return false;
    }
    
    // If this schema has only non-nullable fixed-length fields,
    // there is no null bitmap at all
    if (m_has_only_nonnullable_fixedlen_fields) {
        return false;
    }

    // Get the byte and bit positions in null bitmap
    const size_t null_byte_offset = field.m_nullbit_id >> 3;   // Divide by 8
    const uint8_t null_bit_mask = 1 << (field.m_nullbit_id & 0x7); // Modulo 8
    
    // Check the null bit in the bitmap
    const uint8_t *null_bitmap = reinterpret_cast<const uint8_t*>(payload + m_null_bitmap_begin);
    return (null_bitmap[null_byte_offset] & null_bit_mask) != 0;
}

Datum
Schema::GetField(FieldId field_id, const char *payload) const {
    if (FieldIsNull(field_id, payload)) {
        return Datum::FromNull();
    }

    auto p = GetOffsetAndLength(field_id, payload);
    if (m_field[field_id].m_typlen == -1) {
        // varlen field
        return Datum::FromVarlenBytes(payload + p.first, p.second);
    }

    if (m_field[field_id].m_typbyref) {
        // pass-by-reference fixed-len field
        return Datum::FromVarlenBytes(payload + p.first,
                                      m_field[field_id].m_typlen);
    }


    // pass-by-value fixed-len field
    return Datum::FromFixedlenBytes(payload + p.first, p.second);
}

std::vector<Datum>
Schema::DissemblePayload(const char *payload) const {
    std::vector<Datum> ret;
    FieldId n = GetNumFields();
    for (FieldId i = 0; i < n; ++i) {
        ret.emplace_back(GetField(i, payload));
    }
    return ret;
}

FieldId
Schema::GetFieldIdFromFieldName(absl::string_view field_name) const {
    FieldId n = (FieldId) m_field_names.size();
    for (FieldId i = 0; i < n; ++i) {
        if (field_name == m_field_names[i])
            return i;
    }
    return InvalidFieldId;
}

}   // namespace taco
