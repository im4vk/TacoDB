#include "execution/ProjectionState.h"

namespace taco
{

    ProjectionState::ProjectionState(const Projection *plan, std::unique_ptr<PlanExecState> &&child)
        : PlanExecState(TAG(ProjectionState), std::move(child)), m_plan(plan)
    {
        // Child execution state is stored in the base class
    }

    ProjectionState::~ProjectionState()
    {
        // Cleanup handled automatically
    }

    void
    ProjectionState::init()
    {
        // Initialize the child execution state
        get_input_as<PlanExecState>(0)->init();
        m_current_record_data.clear();
        m_current_record.clear();
    }

    bool
    ProjectionState::next_tuple()
    {
        PlanExecState *child = get_input_as<PlanExecState>(0);

        // Get the next record from the child
        if (!child->next_tuple())
        {
            return false;
        }

        // Get the child's record
        std::vector<NullableDatumRef> child_record = child->get_record();

        // Evaluate all projection expressions
        m_current_record_data.clear();
        m_current_record_data.reserve(m_plan->m_exprs.size());

        for (const auto &expr : m_plan->m_exprs)
        {
            // Evaluate the expression on the child's record
            Datum result = expr->Eval(child_record);
            m_current_record_data.emplace_back(std::move(result));
        }

        // Convert to NullableDatumRef for output
        m_current_record.clear();
        m_current_record.reserve(m_current_record_data.size());
        for (const Datum &datum : m_current_record_data)
        {
            m_current_record.emplace_back(datum);
        }

        return true;
    }

    void
    ProjectionState::node_properties_to_string(std::string &buf, int indent) const
    {
        // For debugging purpose, you can implement it base on your need.
    }

    std::vector<NullableDatumRef>
    ProjectionState::get_record()
    {
        // Return the cached projected record
        return m_current_record;
    }

    void
    ProjectionState::close()
    {
        // Close the child execution state
        get_input_as<PlanExecState>(0)->close();
        m_current_record_data.clear();
        m_current_record.clear();
    }

    void
    ProjectionState::rewind()
    {
        // Rewind the child execution state
        get_input_as<PlanExecState>(0)->rewind();
        m_current_record_data.clear();
        m_current_record.clear();
    }

    Datum
    ProjectionState::save_position() const
    {
        // Save the position of the child execution state
        return get_input_as<PlanExecState>(0)->save_position();
    }

    bool
    ProjectionState::rewind(DatumRef saved_position)
    {
        // Rewind the child to the saved position
        return get_input_as<PlanExecState>(0)->rewind(saved_position);
    }

}
