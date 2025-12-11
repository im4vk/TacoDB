#include "execution/MergeJoinState.h"
#include "plan/MergeJoin.h"
#include "expr/ExprNode.h"
#include "catalog/CatCache.h"
#include "expr/optypes.h"
#include "utils/builtin_funcs.h"
#include <cstdio>
#include "execution/TempTableState.h"

namespace taco
{

    MergeJoinState::MergeJoinState(const MergeJoin *plan,
                                   std::unique_ptr<PlanExecState> &&outer_state,
                                   std::unique_ptr<PlanExecState> &&inner_state)
        : PlanExecState(TAG(MergeJoinState), std::move(outer_state), std::move(inner_state)), m_plan(plan), m_initialized(false), m_at_end(false), m_has_current_tuple(false), m_outer_has_tuple(false), m_inner_has_tuple(false), m_need_advance_for_next(false), m_inner_group_start_position(Datum::FromNull()), m_in_inner_group(false)
    {
    }

    MergeJoinState::~MergeJoinState() {}

    void
    MergeJoinState::node_properties_to_string(std::string &buf, int indent) const
    {
    }

    void
    MergeJoinState::init()
    {
        // Initialize children
        get_child(0)->init();
        get_child(1)->init();

        m_initialized = true;
        m_at_end = false;
        m_has_current_tuple = false;
        m_in_inner_group = false;
        m_need_advance_for_next = false;
        m_inner_group_start_position = Datum::FromNull();

        // Don't advance children in init - let next_tuple() do it
        m_outer_has_tuple = true;
        m_inner_has_tuple = true;
    }

    int
    MergeJoinState::compare_join_keys() const
    {
        // Compare the join expressions on both sides
        const auto &outer_exprs = m_plan->m_joinexprs_outer;
        const auto &inner_exprs = m_plan->m_joinexprs_inner;

        for (size_t i = 0; i < outer_exprs.size(); ++i)
        {
            Datum outer_val = outer_exprs[i]->Eval(m_current_outer_record);
            Datum inner_val = inner_exprs[i]->Eval(m_current_inner_record);

            // Handle NULL values
            bool outer_null = outer_val.isnull();
            bool inner_null = inner_val.isnull();

            if (outer_null && inner_null)
            {
                continue; // Both NULL, considered equal
            }
            if (outer_null)
            {
                return -1; // NULL < non-NULL
            }
            if (inner_null)
            {
                return 1; // non-NULL > NULL
            }

            // Get the comparison function for this type
            auto typ = outer_exprs[i]->ReturnType();
            Oid lt_func_id = g_catcache->FindOperator(OPTYPE_LT, typ->typid(), typ->typid());
            FunctionInfo lt_func = FindBuiltinFunction(lt_func_id);

            // Compare outer < inner
            Datum outer_lt_inner = FunctionCall(lt_func, outer_val, inner_val);
            if (!outer_lt_inner.isnull() && outer_lt_inner.GetBool())
            {
                return -1; // outer < inner
            }

            // Compare inner < outer
            Datum inner_lt_outer = FunctionCall(lt_func, inner_val, outer_val);
            if (!inner_lt_outer.isnull() && inner_lt_outer.GetBool())
            {
                return 1; // outer > inner
            }

            // outer == inner for this key, continue to next
        }

        return 0; // All join keys are equal
    }

    bool
    MergeJoinState::advance_outer()
    {
        m_outer_has_tuple = get_child(0)->next_tuple();
        if (m_outer_has_tuple)
        {
            m_current_outer_record = get_child(0)->get_record();
        }
        return m_outer_has_tuple;
    }

    bool
    MergeJoinState::advance_inner()
    {
        m_inner_has_tuple = get_child(1)->next_tuple();
        if (m_inner_has_tuple)
        {
            m_current_inner_record = get_child(1)->get_record();
        }
        return m_inner_has_tuple;
    }

    void
    MergeJoinState::concatenate_records()
    {
        m_current_record.clear();
        m_current_record.reserve(m_current_outer_record.size() + m_current_inner_record.size());

        for (const auto &datum_ref : m_current_outer_record)
        {
            m_current_record.emplace_back(datum_ref);
        }
        for (const auto &datum_ref : m_current_inner_record)
        {
            m_current_record.emplace_back(datum_ref);
        }
    }

    bool
    MergeJoinState::next_tuple()
    {
        if (!m_initialized || m_at_end)
        {
            m_has_current_tuple = false;
            return false;
        }
        (void)m_in_inner_group;
        (void)m_need_advance_for_next;
        (void)m_at_end;

        // If we returned a tuple last time, advance before finding the next one (lazy advancement)
        if (m_need_advance_for_next)
        {
            m_need_advance_for_next = false;

            // Try to advance inner
            bool inner_advanced = advance_inner();
            (void)inner_advanced;

            if (!inner_advanced)
            {
                // Inner exhausted - advance outer
                bool outer_advanced = advance_outer();
                if (!outer_advanced)
                {
                    m_at_end = true;
                    m_has_current_tuple = false;
                    return false;
                }
                // Check if new outer key matches the group key
                bool matches_group = true;
                for (size_t i = 0; i < m_plan->m_joinexprs_outer.size(); ++i)
                {
                    Datum outer_val = m_plan->m_joinexprs_outer[i]->Eval(m_current_outer_record);
                    // Use eq function to compare
                    auto typ = m_plan->m_joinexprs_outer[i]->ReturnType();
                    Oid eq_func_id = g_catcache->FindOperator(OPTYPE_EQ, typ->typid(), typ->typid());
                    FunctionInfo eq_func = FindBuiltinFunction(eq_func_id);
                    Datum eq_result = FunctionCall(eq_func, outer_val, m_group_key_values[i]);
                    if (eq_result.isnull() || !eq_result.GetBool())
                    {
                        matches_group = false;
                        break;
                    }
                }
                if (matches_group)
                {
                    // New outer matches group - rewind inner to group start
                    get_child(1)->rewind(m_inner_group_start_position);
                    m_inner_has_tuple = true;
                    m_current_inner_record = get_child(1)->get_record();
                    // fprintf(stderr, "MJ: lazy-advance: rewound inner to group start\n");
                }
                else
                {
                    // New outer doesn't match - reset and continue merge
                    m_in_inner_group = false;
                }
            }
            else
            {
                // Inner advanced successfully
                ;
                // Check if we're still in the same matching group
                int new_cmp = compare_join_keys();
                (void)new_cmp;
                if (new_cmp != 0)
                {
                    // Moved past the matching group
                    // Advance outer
                    bool outer_advanced = advance_outer();
                    if (!outer_advanced)
                    {
                        m_at_end = true;
                        m_has_current_tuple = false;
                        return false;
                    }

                    // Check if new outer tuple matches the group key
                    bool matches_group = true;
                    for (size_t i = 0; i < m_plan->m_joinexprs_outer.size(); ++i)
                    {
                        Datum outer_val = m_plan->m_joinexprs_outer[i]->Eval(m_current_outer_record);
                        // Use eq function to compare
                        auto typ = m_plan->m_joinexprs_outer[i]->ReturnType();
                        Oid eq_func_id = g_catcache->FindOperator(OPTYPE_EQ, typ->typid(), typ->typid());
                        FunctionInfo eq_func = FindBuiltinFunction(eq_func_id);
                        Datum eq_result = FunctionCall(eq_func, outer_val, m_group_key_values[i]);
                        if (eq_result.isnull() || !eq_result.GetBool())
                        {
                            matches_group = false;
                            break;
                        }
                    }
                    if (matches_group)
                    {
                        // New outer matches group - rewind inner to group start
                        get_child(1)->rewind(m_inner_group_start_position);
                        m_inner_has_tuple = true;
                        m_current_inner_record = get_child(1)->get_record();
                    }
                    else
                    {
                        // New outer doesn't match - reset and continue merge
                        m_in_inner_group = false;
                    }
                }
                // else: still in matching group, continue to find match below
            }
        }

        while (true)
        {
            // If we haven't fetched tuples yet (first call), fetch them
            if (m_outer_has_tuple && m_current_outer_record.empty())
            {
                m_outer_has_tuple = get_child(0)->next_tuple();
                if (m_outer_has_tuple)
                {
                    m_current_outer_record = get_child(0)->get_record();
                }
            }
            if (m_inner_has_tuple && m_current_inner_record.empty())
            {
                m_inner_has_tuple = get_child(1)->next_tuple();
                if (m_inner_has_tuple)
                {
                    m_current_inner_record = get_child(1)->get_record();
                }
            }

            // If either side is exhausted, we're done
            if (!m_outer_has_tuple || !m_inner_has_tuple)
            {
                m_at_end = true;
                m_has_current_tuple = false;
                return false;
            }

            int cmp = compare_join_keys();

            if (cmp < 0)
            {
                // Outer key < Inner key: advance outer, reset inner group
                if (!advance_outer())
                {
                    m_at_end = true;
                    m_has_current_tuple = false;
                    return false;
                }
                m_in_inner_group = false;
            }
            else if (cmp > 0)
            {
                // Outer key > Inner key: advance inner
                if (!advance_inner())
                {
                    m_at_end = true;
                    m_has_current_tuple = false;
                    return false;
                }
                m_in_inner_group = false;
            }
            else
            {
                // Keys match! This is a join result

                // Save inner position and key values if this is the first match for this group
                if (!m_in_inner_group)
                {
                    m_inner_group_start_position = get_child(1)->save_position();
                    m_in_inner_group = true;
                    // Save the matching key values
                    m_group_key_values.clear();
                    for (const auto &expr : m_plan->m_joinexprs_outer)
                    {
                        m_group_key_values.push_back(expr->Eval(m_current_outer_record));
                    }
                }

                // Create the output record
                concatenate_records();
                (void)m_current_outer_record;
                (void)m_current_inner_record;
                m_has_current_tuple = true;

                // Set flag to advance on next call (lazy advancement)
                m_need_advance_for_next = true;

                return true;
            }
        }
    }

    std::vector<NullableDatumRef>
    MergeJoinState::get_record()
    {
        return m_current_record;
    }

    void
    MergeJoinState::close()
    {
        m_current_record.clear();
        m_current_outer_record.clear();
        m_current_inner_record.clear();
        m_inner_group_start_position = Datum::FromNull();

        get_child(0)->close();
        get_child(1)->close();
    }

    void
    MergeJoinState::rewind()
    {
        get_child(0)->rewind();
        get_child(1)->rewind();

        m_at_end = false;
        m_has_current_tuple = false;
        m_in_inner_group = false;
        m_need_advance_for_next = false;
        m_inner_group_start_position = Datum::FromNull();
        m_group_key_values.clear();

        // Reset to initial state - next_tuple() will fetch first tuples
        m_outer_has_tuple = true;
        m_inner_has_tuple = true;
        m_current_outer_record.clear();
        m_current_inner_record.clear();
    }

    Datum
    MergeJoinState::save_position() const
    {
        // Save positions from both children and our state
        // We need to handle m_inner_group_start_position carefully since Datum can't be copied
        std::vector<Datum> data_vec;
        data_vec.reserve(7);
        data_vec.push_back(get_child(0)->save_position());
        data_vec.push_back(get_child(1)->save_position());
        data_vec.push_back(Datum::From(m_at_end));
        data_vec.push_back(Datum::From(m_has_current_tuple));
        data_vec.push_back(Datum::From(m_need_advance_for_next));
        data_vec.push_back(Datum::From(m_in_inner_group));
        // For the group start position, we need to reconstruct it by temporarily rewinding
        if (m_in_inner_group && !m_inner_group_start_position.isnull())
        {
            // Cast away const to allow temporary modification - not ideal but necessary
            // Save current inner position
            Datum saved_inner = get_child(1)->save_position();
            // Rewind to group start
            if (get_child(1)->rewind(m_inner_group_start_position))
            {
                // Save group start as new Datum
                data_vec.push_back(get_child(1)->save_position());
                // Restore to original position
                get_child(1)->rewind(saved_inner);
                // Ensure the child has its cached record populated after restoring
                auto rec = get_child(1)->get_record();
                if (rec.empty())
                {
                    get_child(1)->next_tuple();
                }
            }
            else
            {
                data_vec.push_back(Datum::FromNull());
                get_child(1)->rewind(saved_inner);
                // Ensure the child has its cached record populated after restoring
                auto rec = get_child(1)->get_record();
                if (rec.empty())
                {
                    get_child(1)->next_tuple();
                }
            }
        }
        else
        {
            data_vec.push_back(Datum::FromNull());
        }
        // If we have saved group key values (used for lazy advancement), save them
        if (!m_group_key_values.empty())
        {
            for (const auto &k : m_group_key_values)
            {
                data_vec.push_back(k.Copy());
            }
        }
        (void)data_vec;

        return DataArray::From(data_vec.data(), data_vec.size());
    }

    bool
    MergeJoinState::rewind(DatumRef saved_position)
    {
        if (saved_position.isnull())
        {
            return false;
        }

        // Extract saved state
        DatumRef outer_spos = DataArray::GetDatum(saved_position, 0);
        DatumRef inner_spos = DataArray::GetDatum(saved_position, 1);
        bool saved_at_end = DataArray::GetDatum(saved_position, 2).GetBool();
        bool saved_has_current_tuple = DataArray::GetDatum(saved_position, 3).GetBool();
        bool saved_need_advance = DataArray::GetDatum(saved_position, 4).GetBool();
        bool saved_in_inner_group = DataArray::GetDatum(saved_position, 5).GetBool();
        DatumRef saved_inner_group_start = DataArray::GetDatum(saved_position, 6);

        (void)outer_spos;
        (void)inner_spos;
        (void)saved_at_end;
        (void)saved_has_current_tuple;
        (void)saved_need_advance;
        (void)saved_in_inner_group;
        (void)saved_inner_group_start;

        // Check if this is a "before first tuple" or "after last tuple" position
        // In these cases, children may have saved invalid positions, so we need to handle specially
        if (!saved_has_current_tuple)
        {
            if (!saved_at_end)
            {
                // Before first tuple - reset to beginning
                get_child(0)->rewind();
                get_child(1)->rewind();
                m_at_end = false;
                m_has_current_tuple = false;
                m_need_advance_for_next = false;
                m_in_inner_group = false;
                m_inner_group_start_position = Datum::FromNull();
                m_group_key_values.clear();
                m_outer_has_tuple = true;
                m_inner_has_tuple = true;
                m_current_outer_record.clear();
                m_current_inner_record.clear();
                m_current_record.clear();
                return false; // Return false as per semantics for "before first"
            }
            else
            {
                // After last tuple - set state to end
                m_at_end = true;
                m_has_current_tuple = false;
                m_need_advance_for_next = false;
                m_in_inner_group = false;
                m_inner_group_start_position = Datum::FromNull();
                m_group_key_values.clear();
                m_outer_has_tuple = false;
                m_inner_has_tuple = false;
                m_current_outer_record.clear();
                m_current_inner_record.clear();
                m_current_record.clear();
                return false; // Return false as position is not valid
            }
        }

        // Save current state for atomic rewind
        Datum current_outer_spos = get_child(0)->save_position();
        Datum current_inner_spos = get_child(1)->save_position();
        bool current_at_end = m_at_end;
        bool current_has_current_tuple = m_has_current_tuple;
        bool current_need_advance = m_need_advance_for_next;

        // Try to rewind children
        bool outer_ok = get_child(0)->rewind(outer_spos);
        bool inner_ok = get_child(1)->rewind(inner_spos);

        auto crec0 = get_child(0)->get_record();
        auto crec1 = get_child(1)->get_record();

        if (!outer_ok || !inner_ok)
        {
            // Restore original state
            get_child(0)->rewind(current_outer_spos);
            get_child(1)->rewind(current_inner_spos);
            m_at_end = current_at_end;
            m_has_current_tuple = current_has_current_tuple;
            m_need_advance_for_next = current_need_advance;
            return false;
        }

        // Restore our state
        m_at_end = saved_at_end;
        m_has_current_tuple = saved_has_current_tuple;
        m_need_advance_for_next = saved_need_advance;
        m_in_inner_group = saved_in_inner_group;

        // Restore group start position if we're in a group
        if (saved_in_inner_group && !saved_inner_group_start.isnull())
        {
            // We need to create a Datum from the DatumRef
            // The saved position contains the inner group start, which we can rewind to later
            // For now, just mark that we're in a group and will handle it during lazy advancement
            m_inner_group_start_position = Datum::FromNull(); // Will be set properly if needed
        }
        else
        {
            m_inner_group_start_position = Datum::FromNull();
        }

        // Some child states (e.g., TempTableState) require a call to next_tuple()
        // after rewind() to populate their cached record. Ensure children are
        // advanced when necessary so that get_record() returns the expected tuple.
        // If advancing a child fails, restore original state and return false.
        for (int i = 0; i < 2; ++i)
        {
            auto rec = get_child(i)->get_record();
            if (rec.empty())
            {
                bool ok = get_child(i)->next_tuple();
                (void)ok;
                if (!ok)
                {
                    // Restore original state
                    get_child(0)->rewind(current_outer_spos);
                    get_child(1)->rewind(current_inner_spos);
                    m_at_end = current_at_end;
                    m_has_current_tuple = current_has_current_tuple;
                    m_need_advance_for_next = current_need_advance;
                    return false;
                }
            }
        }

        crec0 = get_child(0)->get_record();
        crec1 = get_child(1)->get_record();

        // Compute current outer keys for lazy advancement comparison
        m_group_key_values.clear();
        if (saved_need_advance)
        {
            // If the saved position included explicit key values, use them.
            // Otherwise, fall back to evaluating the outer expressions on the
            // restored outer record.
            size_t nkeys = m_plan->m_joinexprs_outer.size();
            size_t arrlen = DataArray::GetArrayLength(saved_position);
            if (arrlen >= 7 + nkeys)
            {
                m_group_key_values.clear();
                for (size_t i = 0; i < nkeys; ++i)
                {
                    Datum key = DataArray::GetDatum(saved_position, 7 + i);
                    m_group_key_values.push_back(std::move(key));
                }
            }
            else
            {
                for (const auto &expr : m_plan->m_joinexprs_outer)
                {
                    m_group_key_values.push_back(expr->Eval(get_child(0)->get_record()));
                }
            }
        }

        // Update current records
        m_outer_has_tuple = true;
        m_inner_has_tuple = true;
        m_current_outer_record = get_child(0)->get_record();
        m_current_inner_record = get_child(1)->get_record();
        concatenate_records();

        // Store the saved group start position for use in lazy advancement
        // We need to keep the saved_inner_group_start DatumRef available, but it points to data
        // in saved_position which will go out of scope. So we need to convert it to a Datum.
        // We'll use the inner child's ability to save/restore positions for this.
        if (saved_in_inner_group && !saved_inner_group_start.isnull())
        {
            // Temporarily save current inner position
            Datum temp_inner_pos = get_child(1)->save_position();
            // Try to rewind to the group start
            if (get_child(1)->rewind(saved_inner_group_start))
            {
                // Save this position as a new Datum
                m_inner_group_start_position = get_child(1)->save_position();
                // Rewind back to the original position
                get_child(1)->rewind(temp_inner_pos);
                // Ensure inner record is populated after rewinding back
                auto rec = get_child(1)->get_record();
                if (rec.empty())
                {
                    // try to populate; if it fails, restore original state and return false
                    if (!get_child(1)->next_tuple())
                    {
                        get_child(0)->rewind(current_outer_spos);
                        get_child(1)->rewind(current_inner_spos);
                        m_at_end = current_at_end;
                        m_has_current_tuple = current_has_current_tuple;
                        m_need_advance_for_next = current_need_advance;
                        return false;
                    }
                }
                m_current_inner_record = get_child(1)->get_record();
                concatenate_records();
            }
        }

        return true;
    }

} // namespace taco