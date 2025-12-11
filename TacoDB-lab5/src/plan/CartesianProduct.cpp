#include "plan/CartesianProduct.h"
#include "execution/CartesianProductState.h"

namespace taco {

CartesianProduct::CartesianProduct(std::unique_ptr<PlanNode>&& left,
                                   std::unique_ptr<PlanNode>&& right)
: PlanNode(TAG(CartesianProduct), std::move(left), std::move(right))
, m_output_schema(nullptr)
{
    // Combine the schemas from left and right children
    const Schema* left_schema = get_child(0)->get_output_schema();
    const Schema* right_schema = get_child(1)->get_output_schema();
    m_output_schema = Schema::Combine(left_schema, right_schema);
}

std::unique_ptr<CartesianProduct>
CartesianProduct::Create(std::unique_ptr<PlanNode>&& left,
       std::unique_ptr<PlanNode>&& right) {

    return absl::WrapUnique(
        new CartesianProduct(std::move(left), std::move(right)));
}

CartesianProduct::~CartesianProduct() {
    delete m_output_schema;
}

void
CartesianProduct::node_properties_to_string(std::string& buf, int indent) const {
    // For debugging purpose, you can implement it base on your need.
}

std::unique_ptr<PlanExecState>
CartesianProduct::create_exec_state() const {
    // Create execution states for children
    auto left_state = get_child(0)->create_exec_state();
    auto right_state = get_child(1)->create_exec_state();
    
    return absl::WrapUnique(
        new CartesianProductState(this, std::move(left_state), std::move(right_state)));
}

const Schema*
CartesianProduct::get_output_schema() const {
    return m_output_schema;
}

}
