#include "expr/Variable.h"
#include "catalog/systables/initoids.h"
#include "catalog/CatCache.h"

namespace taco {

Variable::Variable(const Schema* schema, FieldId fid)
: ExprNode(TAG(Variable))
, m_schema(schema)
, m_fid(fid)
{
    m_type = g_catcache->FindType(m_schema->GetFieldTypeId(m_fid));
}

std::unique_ptr<Variable>
Variable::Create(const Schema* schema, FieldId fid) {
    return absl::WrapUnique(new Variable(schema, fid));
}

Datum
Variable::Eval(const std::vector<NullableDatumRef>& record) const {
    // Access the field from the deserialized record
    // For deserialized records, we can directly access the field via index
    // and make sure to return a value with full ownership (no external refs)
    const NullableDatumRef& field_ref = record[m_fid];
    
    // Return null if the field is null
    if (field_ref.isnull()) {
        return Datum::FromNull();
    }
    
    // Use the schema to get the field, which returns a Datum with full ownership
    // Actually, for deserialized records we need to ensure we return owned data
    // The simplest way is to use the serialized record path through GetField
    // But since we only have the deserialized record, we use DeepCopy with typbyref
    bool isbyref = m_type->typbyref();
    Datum result = field_ref.DeepCopy(isbyref);
    
    // If still has external refs, do another deep copy
    if (result.HasExternalRef()) {
        return result.DeepCopy();
    }
    
    return result;
}

Datum
Variable::Eval(const char* record) const {
    // Use the schema to extract the field from the serialized record
    Datum field = m_schema->GetField(m_fid, record);
    
    // Ensure we return a value with full ownership (no external refs)
    if (field.HasExternalRef()) {
        return field.DeepCopy();
    }
    
    return field;
}

void
Variable::node_properties_to_string(std::string& buf, int indent) const {
    append_indent(buf, indent);
}

}
