cmake_minimum_required(VERSION 3.24)

# Per-binding static QML linter enforcing textFormat: Text.PlainText (or
# TextEdit.PlainText) on every dynamic Text / Label / TextEdit / TextArea /
# SelectableText binding, and PlainText contentItem on dynamic ToolTip bindings
# (both ToolTip { text: ... } and attached ToolTip.text: ...), outside a narrow,
# explicitly verified (file, binding, format) allowlist.
#
#   cmake -DQML_DIR=<client/qml> -P CheckQmlPlainText.cmake

if(NOT QML_DIR)
    message(FATAL_ERROR "QML_DIR is not set")
endif()

# Explicit allowlist of sanitized non-PlainText bindings verified by
# client/tests/app/qml/tst_security_xss.qml.
# Format: "<relative_path>|<objectName_or_id>|<normalized_textFormat>"
set(ALLOWED_RICH_BINDINGS
    "chat/MessageRow.qml|messageBody|root.mobile ? TextEdit.AutoText : TextEdit.RichText"
    "chat/MessageRow.qml|messageSystemNameProbe|Text.StyledText"
    "chat/LinkConfirmDialog.qml|linkAddress|Text.StyledText"
    "settings/UpdatePanel.qml|updateNotes|Text.MarkdownText"
)

# Normalize whitespace in an expression to single spaces for comparison.
function(qml_normalize_ws input out_var)
    string(REGEX REPLACE "[ \t\r\n]+" " " cleaned "${input}")
    string(STRIP "${cleaned}" cleaned)
    set(${out_var} "${cleaned}" PARENT_SCOPE)
endfunction()

# Mask comments and string literals in a single forward scan while preserving
# line breaks so reported line numbers remain exact.
# Simple identifier-like literals "foo" become __LIT_foo__ so objectName values
# stay recoverable without CMake list/semicolon escaping issues; all other
# string literals become __STR__.
function(qml_mask_source raw_content out_var)
    string(REPLACE "\r\n" "\n" src "${raw_content}")
    string(REPLACE "\r" "\n" src "${src}")

    # Quick path: mask double/single strings and comments in token-order using
    # a forward cursor over the earliest of: ", ', //, /*.
    set(out "")
    string(LENGTH "${src}" total_len)
    set(pos 0)

    while(pos LESS total_len)
        string(SUBSTRING "${src}" ${pos} -1 tail)
        string(REGEX MATCH "(\"|'|//|/\\*)" tok "${tail}")
        if(tok STREQUAL "")
            string(APPEND out "${tail}")
            break()
        endif()

        string(FIND "${tail}" "${tok}" rel)
        if(rel GREATER 0)
            string(SUBSTRING "${tail}" 0 ${rel} chunk)
            string(APPEND out "${chunk}")
        endif()
        math(EXPR tok_pos "${pos} + ${rel}")

        if(tok STREQUAL "//")
            # Ignore escaped \/ inside a JS regex literal such as /^https?:\/\//i.
            set(escaped_slash FALSE)
            if(tok_pos GREATER 0)
                math(EXPR prev_pos "${tok_pos} - 1")
                string(SUBSTRING "${src}" ${prev_pos} 1 prev_ch)
                if(prev_ch STREQUAL "\\")
                    set(escaped_slash TRUE)
                endif()
            endif()
            if(escaped_slash)
                string(APPEND out "//")
                math(EXPR pos "${tok_pos} + 2")
            else()
                math(EXPR after_tok "${tok_pos} + 2")
                string(SUBSTRING "${src}" ${after_tok} -1 rest_line)
                string(FIND "${rest_line}" "\n" nl_idx)
                if(nl_idx LESS 0)
                    break()
                endif()
                # Keep the newline itself on the next iteration.
                math(EXPR pos "${after_tok} + ${nl_idx}")
            endif()
        elseif(tok STREQUAL "/*")
            math(EXPR after_tok "${tok_pos} + 2")
            string(SUBSTRING "${src}" ${after_tok} -1 rest_block)
            string(FIND "${rest_block}" "*/" end_idx)
            if(end_idx LESS 0)
                string(REGEX REPLACE "[^\n]" "" only_nls "${rest_block}")
                string(APPEND out "${only_nls}")
                break()
            endif()
            string(SUBSTRING "${rest_block}" 0 ${end_idx} comment_body)
            string(REGEX REPLACE "[^\n]" "" only_nls "${comment_body}")
            string(APPEND out "${only_nls}")
            math(EXPR pos "${after_tok} + ${end_idx} + 2")
        else()
            # String literal starting with " or '.
            set(quote "${tok}")
            string(SUBSTRING "${src}" ${tok_pos} -1 rest_str)
            if(quote STREQUAL "\"")
                string(REGEX MATCH "^\"([^\"\\\\\n]|\\\\.)*\"" full_lit "${rest_str}")
            else()
                string(REGEX MATCH "^'([^'\\\\\n]|\\\\.)*'" full_lit "${rest_str}")
            endif()
            if(full_lit STREQUAL "")
                # Unterminated or regex-adjacent quote: advance by 1 char safely.
                string(APPEND out "${quote}")
                math(EXPR pos "${tok_pos} + 1")
            else()
                string(LENGTH "${full_lit}" lit_len)
                math(EXPR inner_len "${lit_len} - 2")
                if(inner_len GREATER 0)
                    string(SUBSTRING "${full_lit}" 1 ${inner_len} inner)
                else()
                    set(inner "")
                endif()
                if(inner MATCHES "^[A-Za-z0-9_.-]+$")
                    string(APPEND out "__LIT_${inner}__")
                else()
                    string(APPEND out "__STR__")
                endif()
                math(EXPR pos "${tok_pos} + ${lit_len}")
            endif()
        endif()
    endwhile()

    set(${out_var} "${out}" PARENT_SCOPE)
endfunction()

# Extract the balanced `{ ... }` body starting immediately after the opening `{`
# at `after_open` inside `masked`, and return:
# - `out_end`: index immediately after the matching `}`
# - `out_top`: top-level text of the block (with nested `{ ... }` replaced by
#   `__BLK__`, except when immediately preceded by `text:`, which keeps its
#   `{ ... }` body wrapped as `__TEXTBLK__...__ENDTEXTBLK__`).
function(qml_extract_element_body masked after_open out_end out_top)
    string(LENGTH "${masked}" total_len)
    set(pos ${after_open})
    set(depth 1)
    set(top_text "")
    set(in_text_block FALSE)
    set(text_block_depth 0)

    while(pos LESS total_len AND depth GREATER 0)
        string(SUBSTRING "${masked}" ${pos} -1 tail)
        string(REGEX MATCH "[{}]" brace "${tail}")
        if(brace STREQUAL "")
            if(depth EQUAL 1)
                string(APPEND top_text "${tail}")
            endif()
            set(pos ${total_len})
            break()
        endif()

        string(FIND "${tail}" "${brace}" rel)
        if(rel GREATER 0)
            string(SUBSTRING "${tail}" 0 ${rel} seg)
            if(depth EQUAL 1 OR in_text_block)
                string(APPEND top_text "${seg}")
            endif()
        endif()

        math(EXPR bpos "${pos} + ${rel}")
        if(brace STREQUAL "{")
            if(depth EQUAL 1)
                # Detect `text: {` so JS-block text bindings can be analyzed.
                if(top_text MATCHES "(^|[\n;])[ \t]*text[ \t]*:[ \t]*$")
                    set(in_text_block TRUE)
                    set(text_block_depth 2)
                    string(APPEND top_text "{")
                else()
                    string(APPEND top_text "__BLK__")
                endif()
            elseif(in_text_block)
                string(APPEND top_text "{")
            endif()
            math(EXPR depth "${depth} + 1")
        else()
            math(EXPR depth "${depth} - 1")
            if(in_text_block)
                string(APPEND top_text "}")
                if(depth LESS text_block_depth)
                    set(in_text_block FALSE)
                endif()
            endif()
        endif()
        math(EXPR pos "${bpos} + 1")
    endwhile()

    set(${out_end} ${pos} PARENT_SCOPE)
    set(${out_top} "${top_text}" PARENT_SCOPE)
endfunction()

# Extract a top-level property's full expression from `top_text` (already
# stripped of nested element blocks and masked of strings/comments).
function(qml_extract_property top_text prop_name out_found out_expr)
    # Match property at start of string, newline, semicolon, or opening brace.
    string(REGEX MATCH "(^|[\n;{])[ \t]*${prop_name}[ \t]*:" m "${top_text}")
    if(m STREQUAL "")
        set(${out_found} FALSE PARENT_SCOPE)
        set(${out_expr} "" PARENT_SCOPE)
        return()
    endif()

    string(FIND "${top_text}" "${m}" start_m)
    string(LENGTH "${m}" len_m)
    math(EXPR expr_start "${start_m} + ${len_m}")
    string(SUBSTRING "${top_text}" ${expr_start} -1 rest)

    # Trim leading whitespace (including newlines) so a binding split right
    # after `:` is extracted cleanly.
    string(REGEX REPLACE "^[ \t\r\n]+" "" rest "${rest}")

    # JS block binding `{ ... }`
    if(rest MATCHES "^\\{")
        set(depth 0)
        set(pos 0)
        string(LENGTH "${rest}" rlen)
        set(block_str "")
        while(pos LESS rlen)
            string(SUBSTRING "${rest}" ${pos} -1 tail)
            string(REGEX MATCH "[{}]" ch "${tail}")
            if(ch STREQUAL "")
                string(APPEND block_str "${tail}")
                break()
            endif()
            string(FIND "${tail}" "${ch}" rel)
            math(EXPR take "${rel} + 1")
            string(SUBSTRING "${tail}" 0 ${take} seg)
            string(APPEND block_str "${seg}")
            if(ch STREQUAL "{")
                math(EXPR depth "${depth} + 1")
            else()
                math(EXPR depth "${depth} - 1")
            endif()
            math(EXPR pos "${pos} + ${take}")
            if(depth EQUAL 0)
                break()
            endif()
        endwhile()
        set(${out_found} TRUE PARENT_SCOPE)
        set(${out_expr} "${block_str}" PARENT_SCOPE)
        return()
    endif()

    # Standard expression: collect lines while parens/brackets are open or while
    # the next line starts / previous line ends with a continuation operator.
    string(REPLACE ";" "__SEMI__" safe_rest "${rest}")
    string(REPLACE "\n" ";" lines "${safe_rest}")
    set(expr "")
    set(paren_depth 0)
    set(bracket_depth 0)
    set(brace_depth 0)
    set(first_line TRUE)

    foreach(raw_line IN LISTS lines)
        # Restore semicolons inside this line and stop at first top-level `;` or `}`.
        string(REPLACE "__SEMI__" ";" line "${raw_line}")
        if(NOT first_line)
            if(paren_depth EQUAL 0 AND bracket_depth EQUAL 0 AND brace_depth EQUAL 0)
                string(STRIP "${line}" stripped_next)
                string(STRIP "${expr}" stripped_prev)
                set(cont FALSE)
                if(stripped_next MATCHES "^(\\?|:|\\+|\\.|&&|\\|\\|)")
                    set(cont TRUE)
                elseif(stripped_prev MATCHES "(\\?|:|\\+|&&|\\|\\||,)$")
                    set(cont TRUE)
                endif()
                if(NOT cont)
                    break()
                endif()
            endif()
            string(APPEND expr "\n")
        endif()
        set(first_line FALSE)

        # If a semicolon or closing brace appears at depth 0 on this line, terminate there.
        if(paren_depth EQUAL 0 AND bracket_depth EQUAL 0 AND brace_depth EQUAL 0)
            string(FIND "${line}" ";" semi_pos)
            string(FIND "${line}" "}" rbrace_pos)
            string(FIND "${line}" "{" lbrace_pos)
            set(term_pos -1)
            if(semi_pos GREATER_EQUAL 0)
                set(term_pos ${semi_pos})
            endif()
            if(rbrace_pos GREATER_EQUAL 0 AND (lbrace_pos LESS 0 OR rbrace_pos LESS lbrace_pos))
                if(term_pos LESS 0 OR rbrace_pos LESS term_pos)
                    set(term_pos ${rbrace_pos})
                endif()
            endif()
            if(term_pos GREATER_EQUAL 0)
                string(SUBSTRING "${line}" 0 ${term_pos} before_term)
                string(APPEND expr "${before_term}")
                break()
            endif()
        endif()

        string(APPEND expr "${line}")

        # Update paren/bracket/brace balance on this line.
        string(REGEX MATCHALL "\\(" open_p "${line}")
        string(REGEX MATCHALL "\\)" close_p "${line}")
        string(REGEX MATCHALL "\\[" open_k "${line}")
        string(REGEX MATCHALL "\\]" close_k "${line}")
        string(REGEX MATCHALL "\\{" open_b "${line}")
        string(REGEX MATCHALL "\\}" close_b "${line}")
        list(LENGTH open_p n_op)
        list(LENGTH close_p n_cp)
        list(LENGTH open_k n_ok)
        list(LENGTH close_k n_ck)
        list(LENGTH open_b n_ob)
        list(LENGTH close_b n_cb)
        math(EXPR paren_depth "${paren_depth} + ${n_op} - ${n_cp}")
        math(EXPR bracket_depth "${bracket_depth} + ${n_ok} - ${n_ck}")
        math(EXPR brace_depth "${brace_depth} + ${n_ob} - ${n_cb}")
    endforeach()

    string(STRIP "${expr}" expr)
    set(${out_found} TRUE PARENT_SCOPE)
    set(${out_expr} "${expr}" PARENT_SCOPE)
endfunction()

# Check whether a masked `text:` expression is strictly pure-static (string
# literals, pure qsTr/qsTranslate/QT_TR_NOOP without .arg, or ternary / JS
# return blocks whose every output branch is pure-static).
function(qml_is_pure_static_expr expr out_var)
    if(expr MATCHES "\\.arg[ \t\r\n]*\\(")
        set(${out_var} FALSE PARENT_SCOPE)
        return()
    endif()

    qml_normalize_ws("${expr}" norm)

    # Collapse string tokens and pure translation calls to __STATIC__.
    string(REGEX REPLACE "__LIT_[A-Za-z0-9_.-]+__" "__STR__" norm "${norm}")
    string(REGEX REPLACE "(^|[^A-Za-z0-9_])(qsTr|qsTranslate|QT_TR_NOOP)[ \t]*\\([ \t]*__STR__([ \t]*,[ \t]*__STR__)?[ \t]*\\)" "\\1__STATIC__" norm "${norm}")
    string(REPLACE "__STR__" "__STATIC__" norm "${norm}")

    # Handle JS block `{ ... }`: every `return ...` must be pure static.
    if(norm MATCHES "^\\{.*\\}$")
        string(SUBSTRING "${norm}" 1 -1 inner)
        string(LENGTH "${inner}" ilen)
        math(EXPR ilen "${ilen} - 1")
        string(SUBSTRING "${inner}" 0 ${ilen} inner)
        string(REGEX MATCHALL "(^|[^A-Za-z0-9_])return[ \t]+[^;\n{}]+" returns "${inner}")
        list(LENGTH returns ret_count)
        if(ret_count EQUAL 0)
            set(${out_var} FALSE PARENT_SCOPE)
            return()
        endif()
        foreach(ret_stmt IN LISTS returns)
            string(REGEX REPLACE "^[^A-Za-z0-9_]*return[ \t]+" "" ret_val "${ret_stmt}")
            qml_is_pure_static_expr("${ret_val}" branch_ok)
            if(NOT branch_ok)
                set(${out_var} FALSE PARENT_SCOPE)
                return()
            endif()
        endforeach()
        set(${out_var} TRUE PARENT_SCOPE)
        return()
    endif()

    # Strip matching outer parentheses: `(__STATIC__)` -> `__STATIC__`.
    while(norm MATCHES "^\\(.*\\)$")
        string(LENGTH "${norm}" nlen)
        math(EXPR inner_len "${nlen} - 2")
        string(SUBSTRING "${norm}" 1 ${inner_len} candidate)
        # Only strip if outer parens actually match each other.
        set(pdepth 0)
        set(matched_outer TRUE)
        set(scan "${candidate}")
        while(TRUE)
            string(REGEX MATCH "[()]" ch "${scan}")
            if(ch STREQUAL "")
                break()
            endif()
            string(FIND "${scan}" "${ch}" idx)
            if(ch STREQUAL "(")
                math(EXPR pdepth "${pdepth} + 1")
            else()
                math(EXPR pdepth "${pdepth} - 1")
                if(pdepth LESS 0)
                    set(matched_outer FALSE)
                    break()
                endif()
            endif()
            math(EXPR nxt "${idx} + 1")
            string(SUBSTRING "${scan}" ${nxt} -1 scan)
        endwhile()
        if(matched_outer AND pdepth EQUAL 0)
            string(STRIP "${candidate}" norm)
        else()
            break()
        endif()
    endwhile()

    if(norm STREQUAL "__STATIC__")
        set(${out_var} TRUE PARENT_SCOPE)
        return()
    endif()

    # Handle ternary `<cond> ? <true_branch> : <false_branch>` at depth 0.
    string(FIND "${norm}" "?" any_q)
    string(FIND "${norm}" ":" any_c)
    if(any_q GREATER_EQUAL 0 AND any_c GREATER any_q)
        # Find first top-level `?` (ignoring optional chaining `?.`!).
        set(pos 0)
        string(LENGTH "${norm}" nlen)
        set(dp 0)
        set(dk 0)
        set(qpos -1)
        while(pos LESS nlen)
            string(SUBSTRING "${norm}" ${pos} -1 tail)
            string(REGEX MATCH "[]()[?]" ch "${tail}")
            if(ch STREQUAL "")
                break()
            endif()
            string(FIND "${tail}" "${ch}" rel)
            math(EXPR cpos "${pos} + ${rel}")
            if(ch STREQUAL "(")
                math(EXPR dp "${dp} + 1")
            elseif(ch STREQUAL ")")
                math(EXPR dp "${dp} - 1")
            elseif(ch STREQUAL "[")
                math(EXPR dk "${dk} + 1")
            elseif(ch STREQUAL "]")
                math(EXPR dk "${dk} - 1")
            elseif(ch STREQUAL "?" AND dp EQUAL 0 AND dk EQUAL 0)
                math(EXPR next_p "${cpos} + 1")
                set(is_opt FALSE)
                if(next_p LESS nlen)
                    string(SUBSTRING "${norm}" ${next_p} 1 after_q)
                    if(after_q STREQUAL "." OR after_q STREQUAL "?")
                        set(is_opt TRUE)
                    endif()
                endif()
                if(NOT is_opt)
                    set(qpos ${cpos})
                    break()
                elseif(after_q STREQUAL "?")
                    math(EXPR pos "${cpos} + 2")
                    continue()
                endif()
            endif()
            math(EXPR pos "${cpos} + 1")
        endwhile()

        if(qpos GREATER_EQUAL 0)
            # Find matching `:` for this `?` at depth 0.
            math(EXPR pos "${qpos} + 1")
            set(dp 0)
            set(dk 0)
            set(dq 0)
            set(colon_pos -1)
            while(pos LESS nlen)
                string(SUBSTRING "${norm}" ${pos} -1 tail)
                string(REGEX MATCH "[]()[?:]" ch "${tail}")
                if(ch STREQUAL "")
                    break()
                endif()
                string(FIND "${tail}" "${ch}" rel)
                math(EXPR cpos "${pos} + ${rel}")
                if(ch STREQUAL "(")
                    math(EXPR dp "${dp} + 1")
                elseif(ch STREQUAL ")")
                    math(EXPR dp "${dp} - 1")
                elseif(ch STREQUAL "[")
                    math(EXPR dk "${dk} + 1")
                elseif(ch STREQUAL "]")
                    math(EXPR dk "${dk} - 1")
                elseif(dp EQUAL 0 AND dk EQUAL 0)
                    if(ch STREQUAL "?")
                        math(EXPR next_p "${cpos} + 1")
                        set(is_opt FALSE)
                        if(next_p LESS nlen)
                            string(SUBSTRING "${norm}" ${next_p} 1 after_q)
                            if(after_q STREQUAL "." OR after_q STREQUAL "?")
                                set(is_opt TRUE)
                            endif()
                        endif()
                        if(NOT is_opt)
                            math(EXPR dq "${dq} + 1")
                        elseif(after_q STREQUAL "?")
                            math(EXPR pos "${cpos} + 2")
                            continue()
                        endif()
                    elseif(ch STREQUAL ":")
                        if(dq EQUAL 0)
                            set(colon_pos ${cpos})
                            break()
                        endif()
                        math(EXPR dq "${dq} - 1")
                    endif()
                endif()
                math(EXPR pos "${cpos} + 1")
            endwhile()

            if(colon_pos GREATER qpos)
                math(EXPR b1_start "${qpos} + 1")
                math(EXPR b1_len "${colon_pos} - ${b1_start}")
                math(EXPR b2_start "${colon_pos} + 1")
                string(SUBSTRING "${norm}" ${b1_start} ${b1_len} branch1)
                string(SUBSTRING "${norm}" ${b2_start} -1 branch2)
                string(STRIP "${branch1}" branch1)
                string(STRIP "${branch2}" branch2)
                qml_is_pure_static_expr("${branch1}" ok1)
                if(ok1)
                    qml_is_pure_static_expr("${branch2}" ok2)
                    if(ok2)
                        set(${out_var} TRUE PARENT_SCOPE)
                        return()
                    endif()
                endif()
            endif()
        endif()
    endif()

    set(${out_var} FALSE PARENT_SCOPE)
endfunction()

# Check one QML source string. Appends human-readable error strings to
# `out_errors` and matched allowlist keys to `out_matched_allowlist`.
function(qml_check_source shown raw_content allowlist out_errors out_matched_allowlist)
    set(errors "")
    set(matched_keys "")

    qml_mask_source("${raw_content}" masked)

    # Collect IDs whose `.text` is aliased outward via `property alias x: id.text`.
    set(aliased_text_ids "")
    string(REGEX MATCHALL "property[ \t]+alias[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]*:[ \t]*[A-Za-z_][A-Za-z0-9_]*\\.text([^A-Za-z0-9_]|$)" alias_hits "${masked}")
    foreach(ah IN LISTS alias_hits)
        if(ah MATCHES ":[ \t]*([A-Za-z_][A-Za-z0-9_]*)\\.text")
            list(APPEND aliased_text_ids "${CMAKE_MATCH_1}")
        endif()
    endforeach()

    # Determine the start offset of the root QML element (first TopType {).
    set(root_elem_pos -1)
    string(REGEX MATCH "(^|\n)[ \t]*[A-Z][A-Za-z0-9_.]*[ \t\n]*\\{" root_m "${masked}")
    if(NOT root_m STREQUAL "")
        string(FIND "${masked}" "${root_m}" root_m_pos)
        string(FIND "${root_m}" "{" root_brace_rel)
        math(EXPR root_elem_pos "${root_m_pos} + ${root_brace_rel}")
    endif()

    set(pos 0)
    string(LENGTH "${masked}" mlen)
    while(pos LESS mlen)
        string(SUBSTRING "${masked}" ${pos} -1 tail)
        string(REGEX MATCH "(^|[^A-Za-z0-9_])([A-Za-z_][A-Za-z0-9_]*\\.)?(Text|Label|TextEdit|TextArea|SelectableText|ToolTip)[ \t\n]*\\{" hit "${tail}")
        if(hit STREQUAL "")
            break()
        endif()

        set(elem_type "${CMAKE_MATCH_3}")
        string(FIND "${tail}" "${hit}" rel)
        string(LENGTH "${hit}" hit_len)
        math(EXPR hit_start "${pos} + ${rel}")
        math(EXPR brace_pos "${hit_start} + ${hit_len} - 1")
        math(EXPR after_open "${brace_pos} + 1")

        # Advance cursor past the opening `{` so nested elements are also checked.
        set(pos ${after_open})

        # Compute 1-based line number of the element declaration.
        string(SUBSTRING "${masked}" 0 ${brace_pos} before_elem)
        string(REGEX MATCHALL "\n" nls "${before_elem}")
        list(LENGTH nls line_num)
        math(EXPR line_num "${line_num} + 1")

        set(is_root FALSE)
        if(brace_pos EQUAL root_elem_pos)
            set(is_root TRUE)
        endif()

        qml_extract_element_body("${masked}" ${after_open} _end_pos top_text)
        qml_extract_property("${top_text}" "textFormat" has_fmt fmt_expr)
        qml_extract_property("${top_text}" "text" has_text text_expr)
        qml_extract_property("${top_text}" "objectName" has_obj obj_expr)
        qml_extract_property("${top_text}" "id" has_id id_expr)

        set(binding_name "")
        if(has_obj AND obj_expr MATCHES "^__LIT_([A-Za-z0-9_.-]+)__$")
            set(binding_name "${CMAKE_MATCH_1}")
        elseif(has_id)
            qml_normalize_ws("${id_expr}" binding_name)
        endif()

        set(is_aliased FALSE)
        if(has_id)
            qml_normalize_ws("${id_expr}" clean_id)
            list(FIND aliased_text_ids "${clean_id}" alias_idx)
            if(alias_idx GREATER_EQUAL 0)
                set(is_aliased TRUE)
            endif()
        endif()

        # ToolTip defaults its built-in contentItem to Text.AutoText (which
        # renders HTML and fetches remote <img> on hover). An explicit
        # contentItem is audited by the Text/Label loop; without contentItem,
        # dynamic text bindings are rejected.
        if(elem_type STREQUAL "ToolTip")
            qml_extract_property("${top_text}" "contentItem" has_content _content_expr)
            if(has_content)
                continue()
            endif()
            if(is_root OR is_aliased)
                list(APPEND errors "${shown}:${line_num}: ToolTip (${binding_name}) exposes external text without PlainText contentItem")
                continue()
            endif()
            if(NOT has_text)
                continue()
            endif()
            qml_is_pure_static_expr("${text_expr}" is_static)
            if(NOT is_static)
                qml_normalize_ws("${text_expr}" short_expr)
                string(LENGTH "${short_expr}" slen)
                if(slen GREATER 80)
                    string(SUBSTRING "${short_expr}" 0 80 short_expr)
                    string(APPEND short_expr "...")
                endif()
                list(APPEND errors "${shown}:${line_num}: ToolTip (${binding_name}) has dynamic text binding without PlainText contentItem (${short_expr})")
            endif()
            continue()
        endif()

        qml_normalize_ws("${fmt_expr}" norm_fmt)

        # Case 1: Explicit PlainText format -> always safe.
        set(is_plain FALSE)
        if(has_fmt)
            if(elem_type STREQUAL "Text" OR elem_type STREQUAL "Label")
                if(norm_fmt STREQUAL "Text.PlainText")
                    set(is_plain TRUE)
                endif()
            else()
                if(norm_fmt STREQUAL "TextEdit.PlainText" OR norm_fmt STREQUAL "Text.PlainText")
                    set(is_plain TRUE)
                endif()
            endif()
        endif()

        if(is_plain)
            continue()
        endif()

        # Case 2: Explicit non-PlainText textFormat -> must match exact allowlist entry.
        if(has_fmt)
            set(allow_key "${shown}|${binding_name}|${norm_fmt}")
            list(FIND allowlist "${allow_key}" allow_idx)
            if(allow_idx GREATER_EQUAL 0)
                list(APPEND matched_keys "${allow_key}")
                continue()
            endif()
            list(APPEND errors "${shown}:${line_num}: ${elem_type} (${binding_name}) uses non-PlainText textFormat '${norm_fmt}' outside explicit allowlist")
            continue()
        endif()

        # Case 3: No textFormat specified.
        # Root Text/Label/TextEdit/SelectableText components and aliased text
        # targets accept external caller strings and must default to PlainText.
        if(is_root OR is_aliased)
            list(APPEND errors "${shown}:${line_num}: ${elem_type} (${binding_name}) exposes external text without textFormat: PlainText")
            continue()
        endif()

        if(NOT has_text)
            continue()
        endif()

        qml_is_pure_static_expr("${text_expr}" is_static)
        if(NOT is_static)
            qml_normalize_ws("${text_expr}" short_expr)
            string(LENGTH "${short_expr}" slen)
            if(slen GREATER 80)
                string(SUBSTRING "${short_expr}" 0 80 short_expr)
                string(APPEND short_expr "...")
            endif()
            list(APPEND errors "${shown}:${line_num}: ${elem_type} (${binding_name}) has dynamic text binding without textFormat: Text.PlainText (${short_expr})")
        endif()
    endwhile()

    # Audit attached `ToolTip.text: <expr>` bindings across the file. Attached
    # ToolTip uses Qt's shared ToolTip.toolTip whose default contentItem uses
    # Text.AutoText, so dynamic attached ToolTip.text bindings are unsafe.
    set(tpos 0)
    while(tpos LESS mlen)
        string(SUBSTRING "${masked}" ${tpos} -1 ttail)
        string(REGEX MATCH "(^|[\n;{])[ \t]*([A-Za-z_][A-Za-z0-9_]*\\.)?ToolTip\\.text[ \t]*:" thit "${ttail}")
        if(thit STREQUAL "")
            break()
        endif()

        string(FIND "${ttail}" "${thit}" trel)
        string(LENGTH "${thit}" thit_len)
        math(EXPR thit_start "${tpos} + ${trel}")
        math(EXPR tprop_end "${thit_start} + ${thit_len}")

        string(SUBSTRING "${masked}" 0 ${tprop_end} tbefore)
        string(REGEX MATCHALL "\n" tnls "${tbefore}")
        list(LENGTH tnls tline_num)
        math(EXPR tline_num "${tline_num} + 1")

        # Extract the binding expression starting at `thit_start` using the
        # existing property extractor (supporting both `ToolTip.text` and
        # qualified aliases such as `Controls.ToolTip.text`).
        string(SUBSTRING "${masked}" ${thit_start} -1 tsuffix)
        qml_extract_property("${tsuffix}" "([A-Za-z_][A-Za-z0-9_]*\\.)?ToolTip\\.text" _thas texpr)

        # Advance cursor past `ToolTip.text:` so subsequent occurrences are scanned.
        set(tpos ${tprop_end})

        if(_thas)
            qml_is_pure_static_expr("${texpr}" tis_static)
            if(NOT tis_static)
                qml_normalize_ws("${texpr}" tshort_expr)
                string(LENGTH "${tshort_expr}" tslen)
                if(tslen GREATER 80)
                    string(SUBSTRING "${tshort_expr}" 0 80 tshort_expr)
                    string(APPEND tshort_expr "...")
                endif()
                list(APPEND errors "${shown}:${tline_num}: attached ToolTip.text has dynamic binding without PlainText (use PlainToolTip or explicit ToolTip with Text.PlainText contentItem): (${tshort_expr})")
            endif()
        endif()
    endwhile()

    set(${out_errors} "${errors}" PARENT_SCOPE)
    set(${out_matched_allowlist} "${matched_keys}" PARENT_SCOPE)
endfunction()

# Built-in self-test ensuring the linter catches synthetic violations and
# accepts safe patterns cleanly.
function(qml_run_self_tests)
    set(empty_allow "")

    # 1. Dynamic Text without textFormat -> MUST FAIL.
    qml_check_source("synthetic/Dynamic.qml"
        "import QtQuick\nItem { Text { text: model.displayName } }\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "Self-test 1 failed: expected 1 violation for dynamic Text, got ${n}")
    endif()

    # 2. qsTr().arg(...) without textFormat -> MUST FAIL.
    qml_check_source("synthetic/Arg.qml"
        "import QtQuick\nItem { Text { text: qsTr(\"Hello %1\").arg(user.name) } }\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "Self-test 2 failed: expected 1 violation for qsTr().arg(), got ${n}")
    endif()

    # 3. Unallowlisted RichText -> MUST FAIL.
    qml_check_source("synthetic/Rich.qml"
        "import QtQuick\nItem { Text { text: user.bio; textFormat: Text.RichText } }\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "Self-test 3 failed: expected 1 violation for unallowlisted RichText, got ${n}")
    endif()

    # 4. Dynamic Label, TextEdit, and SelectableText without PlainText -> MUST FAIL (3).
    qml_check_source("synthetic/Types.qml"
        "import QtQuick\nItem {\n  Label { text: server.name }\n  TextEdit { text: msg.body }\n  SelectableText { text: msg.author }\n}\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 3)
        message(FATAL_ERROR "Self-test 4 failed: expected 3 violations for Label/TextEdit/SelectableText, got ${n}")
    endif()

    # 5. Child element textFormat must NOT mask outer Text's missing textFormat -> MUST FAIL.
    qml_check_source("synthetic/NestedSpoof.qml"
        "import QtQuick\nItem { Text { text: user.name; Text { text: qsTr(\"ok\"); textFormat: Text.PlainText } } }\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "Self-test 5 failed: expected 1 violation for child-spoofed Text, got ${n}")
    endif()

    # 6. String literal containing // must NOT swallow subsequent dynamic Text -> MUST FAIL.
    qml_check_source("synthetic/SlashInString.qml"
        "import QtQuick\nItem { property string u: \"https://example.com\"; Text { text: u } }\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "Self-test 6 failed: expected 1 violation after // inside string, got ${n}")
    endif()

    # 7. Root Text component and aliased Text without PlainText -> MUST FAIL (2).
    qml_check_source("synthetic/RootText.qml"
        "import QtQuick\nText { color: Theme.textNormal }\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "Self-test 7a failed: expected 1 violation for root Text without PlainText, got ${n}")
    endif()
    qml_check_source("synthetic/AliasedText.qml"
        "import QtQuick\nItem { property alias title: t.text; Text { id: t } }\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "Self-test 7b failed: expected 1 violation for aliased Text without PlainText, got ${n}")
    endif()

    # 8. Safe cases: PlainText, pure literal, pure qsTr, pure ternary, pure block -> MUST PASS (0).
    qml_check_source("synthetic/Safe.qml"
        "import QtQuick\nItem {\n  Text { text: user.name; textFormat: Text.PlainText }\n  TextEdit { text: body; textFormat: TextEdit.PlainText }\n  Text { text: \"Static\" }\n  Text { text: qsTr(\"Hello\") }\n  Text { text: ok ? qsTr(\"Yes\") : qsTranslate(\"Ctx\", \"No\") }\n  Text { text: { if (ok) return qsTr(\"A\"); return qsTr(\"B\"); } }\n}\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 0)
        message(FATAL_ERROR "Self-test 8 failed: expected 0 violations for safe bindings, got ${n}: ${errs}")
    endif()

    # 9. Exact allowlist match succeeds; altered format fails.
    set(test_allow "synthetic/Allow.qml|richBody|Text.StyledText")
    qml_check_source("synthetic/Allow.qml"
        "import QtQuick\nItem { Text { objectName: \"richBody\"; text: sanitized; textFormat: Text.StyledText } }\n"
        "${test_allow}" errs matched)
    list(LENGTH errs n)
    list(LENGTH matched mn)
    if(NOT n EQUAL 0 OR NOT mn EQUAL 1)
        message(FATAL_ERROR "Self-test 9a failed: expected allowlisted binding to pass (errs=${n}, matched=${mn})")
    endif()
    qml_check_source("synthetic/Allow.qml"
        "import QtQuick\nItem { Text { objectName: \"richBody\"; text: sanitized; textFormat: Text.RichText } }\n"
        "${test_allow}" errs matched)
    list(LENGTH errs n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "Self-test 9b failed: expected altered format to fail allowlist check, got ${n}")
    endif()

    # 10. Namespace-qualified Controls.Label and nested dynamic Text inside PlainText parent -> MUST FAIL (2).
    qml_check_source("synthetic/QualifiedAndNested.qml"
        "import QtQuick\nItem {\n  Controls.Label { text: server.name }\n  Text { text: user.name; textFormat: Text.PlainText; Text { text: user.bio } }\n}\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 2)
        message(FATAL_ERROR "Self-test 10 failed: expected 2 violations for qualified Label and nested dynamic Text, got ${n}")
    endif()

    # 11. Commented-out or string-quoted Text elements must NOT trigger false positives -> MUST PASS (0).
    qml_check_source("synthetic/CommentsOnly.qml"
        "import QtQuick\nItem {\n  // Text { text: evil }\n  /* Label { text: evil } */\n  property string sample: \"Text { text: evil }\"\n}\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 0)
        message(FATAL_ERROR "Self-test 11 failed: expected 0 violations for comments/strings, got ${n}: ${errs}")
    endif()

    # 12. Multiline binding split immediately after `textFormat:` -> MUST PASS (0).
    qml_check_source("synthetic/MultilineFormat.qml"
        "import QtQuick\nItem { Text { text: user.name; textFormat:\n    Text.PlainText } }\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 0)
        message(FATAL_ERROR "Self-test 12 failed: expected 0 violations for multiline textFormat binding, got ${n}: ${errs}")
    endif()

    # 13. Dynamic attached ToolTip.text and ToolTip { text: ... } without contentItem -> MUST FAIL (2).
    qml_check_source("synthetic/UnsafeToolTip.qml"
        "import QtQuick\nItem {\n  ToolTip.visible: hovered\n  ToolTip.text: member.channelName\n  ToolTip { text: root.time }\n}\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 2)
        message(FATAL_ERROR "Self-test 13 failed: expected 2 violations for dynamic ToolTip bindings, got ${n}: ${errs}")
    endif()

    # 14. Static ToolTip.text, ToolTip with PlainText contentItem, and PlainToolTip -> MUST PASS (0).
    qml_check_source("synthetic/SafeToolTip.qml"
        "import QtQuick\nItem {\n  ToolTip.visible: hovered\n  ToolTip.text: ok ? qsTr(\"Yes\") : qsTr(\"No\")\n  ToolTip { text: root.time; contentItem: Text { text: parent.text; textFormat: Text.PlainText } }\n  PlainToolTip { text: member.channelName }\n}\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 0)
        message(FATAL_ERROR "Self-test 14 failed: expected 0 violations for safe ToolTip bindings, got ${n}: ${errs}")
    endif()

    # 15a. Inline `{ ToolTip.text: ...; ... }` -> MUST FAIL (1).
    qml_check_source("synthetic/BypassToolTipInlineSemi.qml"
        "import QtQuick\nItem { Button { ToolTip.text: user.name; ToolTip.visible: hovered } }\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "Self-test 15a failed: expected 1 violation for inline ToolTip.text with semicolon, got ${n}: ${errs}")
    endif()

    # 15b. Inline `{ ToolTip.text: ... }` without semicolon -> MUST FAIL (1).
    qml_check_source("synthetic/BypassToolTipInlineBrace.qml"
        "import QtQuick\nItem { Button { ToolTip.text: user.name } }\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "Self-test 15b failed: expected 1 violation for inline ToolTip.text before closing brace, got ${n}: ${errs}")
    endif()

    # 15c. Qualified `Controls.ToolTip.text: ...` -> MUST FAIL (1).
    qml_check_source("synthetic/BypassToolTipQualified.qml"
        "import QtQuick\nItem { Controls.ToolTip.text: user.name }\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 1)
        message(FATAL_ERROR "Self-test 15c failed: expected 1 violation for qualified Controls.ToolTip.text, got ${n}: ${errs}")
    endif()

    # 15d. Inline static `{ ToolTip.text: qsTr(\"OK\") }` -> MUST PASS (0).
    qml_check_source("synthetic/SafeToolTipInlineStatic.qml"
        "import QtQuick\nItem { Button { ToolTip.text: qsTr(\"OK\") } }\n"
        "${empty_allow}" errs _m)
    list(LENGTH errs n)
    if(NOT n EQUAL 0)
        message(FATAL_ERROR "Self-test 15d failed: expected 0 violations for inline static ToolTip.text, got ${n}: ${errs}")
    endif()
endfunction()

if(NOT SKIP_SELF_TEST)
    qml_run_self_tests()
endif()

file(GLOB_RECURSE qml_files "${QML_DIR}/*.qml")
list(SORT qml_files)

set(all_violations "")
set(all_matched_allowlist "")
foreach(file IN LISTS qml_files)
    file(RELATIVE_PATH shown "${QML_DIR}" "${file}")
    file(READ "${file}" content)
    qml_check_source("${shown}" "${content}" "${ALLOWED_RICH_BINDINGS}" file_errors file_matched)
    if(file_errors)
        list(APPEND all_violations ${file_errors})
    endif()
    if(file_matched)
        list(APPEND all_matched_allowlist ${file_matched})
    endif()
endforeach()

# Verify every allowlist entry is live (no stale allowlist drift).
foreach(entry IN LISTS ALLOWED_RICH_BINDINGS)
    list(FIND all_matched_allowlist "${entry}" found_idx)
    if(found_idx LESS 0)
        list(APPEND all_violations "Stale allowlist entry not matched in ${QML_DIR}: ${entry}")
    endif()
endforeach()

list(LENGTH all_violations violation_count)
if(violation_count GREATER 0)
    foreach(err IN LISTS all_violations)
        message(SEND_ERROR "${err}")
    endforeach()
    message(FATAL_ERROR "${violation_count} QML textFormat violation(s) found; set textFormat: Text.PlainText on dynamic Text/Label/TextEdit bindings")
endif()

list(LENGTH qml_files checked_count)
list(LENGTH ALLOWED_RICH_BINDINGS allowed_count)
message(STATUS "${checked_count} QML files pass PlainText check (${allowed_count} allowlisted sanitized bindings, self-test passed)")
