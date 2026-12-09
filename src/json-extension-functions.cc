/**
 * Copyright (c) 2014, Timothy Stack
 *
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * * Redistributions of source code must retain the above copyright notice, this
 * list of conditions and the following disclaimer.
 * * Redistributions in binary form must reproduce the above copyright notice,
 * this list of conditions and the following disclaimer in the documentation
 * and/or other materials provided with the distribution.
 * * Neither the name of Timothy Stack nor the names of its contributors
 * may be used to endorse or promote products derived from this software
 * without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE REGENTS AND CONTRIBUTORS ''AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 * WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE REGENTS OR CONTRIBUTORS BE LIABLE FOR ANY
 * DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 * (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 * LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
 * ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 * SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * @file json-extension-functions.cc
 */

#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "ArenaAlloc/arenaalloc.h"
#include "config.h"
#include "hyperloglog.hpp"
#include "mapbox/variant.hpp"
#include "robin_hood/robin_hood.h"
#include "scn/scan.h"
#include "sqlite-extension-func.hh"
#include "sqlite3.h"
#include "vtab_module.hh"
#include "vtab_module_json.hh"
#include "yajl/api/yajl_gen.h"
#include "yajlpp/json_op.hh"
#include "yajlpp/yajlpp.hh"

#define JSON_SUBTYPE 74 /* Ascii for "J" */

namespace {

void
gen_json_real(yajl_gen gen, double value)
{
    if (std::isfinite(value)) {
        yajl_gen_double(gen, value);
    } else {
        yajl_gen_null(gen);
    }
}

class sql_json_op : public json_op {
public:
    explicit sql_json_op(json_ptr& ptr) : json_op(ptr) {};

    int sjo_type{-1};
    std::string sjo_str;
    int64_t sjo_int{0};
    double sjo_float{0.0};
};

void
null_or_default(sqlite3_context* context, int argc, sqlite3_value* argv[])
{
    if (argc > 2) {
        sqlite3_result_value(context, argv[2]);
    } else {
        sqlite3_result_null(context);
    }
}

struct contains_userdata {
    mapbox::util::variant<string_fragment, sqlite3_int64, double, bool>
        cu_match_value{false};
    size_t cu_depth{0};
    bool cu_result{false};
};

int
contains_string(void* ctx,
                const unsigned char* str,
                size_t len,
                yajl_string_props_t*)
{
    auto sf = string_fragment::from_bytes(str, len);
    auto& cu = *((contains_userdata*) ctx);

    if (cu.cu_depth <= 1 && cu.cu_match_value.get<string_fragment>() == sf) {
        cu.cu_result = true;
    }

    return 1;
}

/**
 * Compare the number token as written, instead of having yajl convert it,
 * so that a number too big for an integer does not fail the parse.
 */
int
contains_number(void* ctx, const char* num, size_t len)
{
    auto& cu = *((contains_userdata*) ctx);

    if (cu.cu_depth > 1) {
        return 1;
    }

    const auto num_sv = std::string_view{num, len};
    if (cu.cu_match_value.is<sqlite3_int64>()) {
        auto scan_int_res = scn::scan_value<int64_t>(num_sv);
        if (scan_int_res && scan_int_res->range().empty()) {
            if (scan_int_res->value() == cu.cu_match_value.get<sqlite3_int64>())
            {
                cu.cu_result = true;
            }
            return 1;
        }
    }

    auto scan_float_res = scn::scan_value<double>(num_sv);
    if (scan_float_res && scan_float_res->range().empty()) {
        const auto needle = cu.cu_match_value.is<double>()
            ? cu.cu_match_value.get<double>()
            : (double) cu.cu_match_value.get<sqlite3_int64>();

        if (scan_float_res->value() == needle) {
            cu.cu_result = true;
        }
    }

    return 1;
}

int
contains_null(void* ctx)
{
    auto& cu = *((contains_userdata*) ctx);

    if (cu.cu_depth <= 1) {
        cu.cu_result = true;
    }

    return 1;
}

bool
json_contains(vtab_types::nullable<string_fragment> nullable_json_in,
              sqlite3_value* value)
{
    if (!nullable_json_in.n_value || nullable_json_in.n_value->empty()) {
        return false;
    }

    const auto json_in = nullable_json_in.n_value.value();

    yajl_callbacks cb{};
    contains_userdata cu;
    auto handle = yajlpp::alloc_handle(&cb, &cu);

    cb.yajl_start_array = +[](void* ctx) {
        auto& cu = *((contains_userdata*) ctx);

        cu.cu_depth += 1;

        return 1;
    };
    cb.yajl_end_array = +[](void* ctx) {
        auto& cu = *((contains_userdata*) ctx);

        cu.cu_depth -= 1;

        return 1;
    };
    cb.yajl_start_map = +[](void* ctx) {
        auto& cu = *((contains_userdata*) ctx);

        cu.cu_depth += 2;

        return 1;
    };
    cb.yajl_end_map = +[](void* ctx) {
        auto& cu = *((contains_userdata*) ctx);

        cu.cu_depth -= 2;

        return 1;
    };

    switch (sqlite3_value_type(value)) {
        case SQLITE3_TEXT:
            cb.yajl_string = contains_string;
            cu.cu_match_value = string_fragment::from_bytes(
                sqlite3_value_text(value), sqlite3_value_bytes(value));
            break;
        case SQLITE_INTEGER:
            cb.yajl_number = contains_number;
            cu.cu_match_value = sqlite3_value_int64(value);
            break;
        case SQLITE_FLOAT:
            cb.yajl_number = contains_number;
            cu.cu_match_value = sqlite3_value_double(value);
            break;
        case SQLITE_NULL:
            cb.yajl_null = contains_null;
            break;
    }

    if (yajl_parse(handle.in(), json_in.udata(), json_in.length())
            != yajl_status_ok
        || yajl_complete_parse(handle.in()) != yajl_status_ok)
    {
        throw yajlpp_error(handle.in(), json_in.data(), json_in.length());
    }

    return cu.cu_result;
}

int
gen_handle_null(void* ctx)
{
    sql_json_op* sjo = (sql_json_op*) ctx;
    yajl_gen gen = (yajl_gen) sjo->jo_ptr_data;

    if (sjo->jo_ptr.jp_state == json_ptr::match_state_t::DONE) {
        sjo->sjo_type = SQLITE_NULL;
    } else {
        sjo->jo_ptr_error_code = yajl_gen_null(gen);
    }

    return sjo->jo_ptr_error_code == yajl_gen_status_ok;
}

static int
gen_handle_boolean(void* ctx, int boolVal)
{
    sql_json_op* sjo = (sql_json_op*) ctx;
    yajl_gen gen = (yajl_gen) sjo->jo_ptr_data;

    if (sjo->jo_ptr.jp_state == json_ptr::match_state_t::DONE) {
        sjo->sjo_type = SQLITE_INTEGER;
        sjo->sjo_int = boolVal;
    } else {
        sjo->jo_ptr_error_code = yajl_gen_bool(gen, boolVal);
    }

    return sjo->jo_ptr_error_code == yajl_gen_status_ok;
}

static int
gen_handle_string(void* ctx,
                  const unsigned char* stringVal,
                  size_t len,
                  yajl_string_props_t* props)
{
    sql_json_op* sjo = (sql_json_op*) ctx;
    yajl_gen gen = (yajl_gen) sjo->jo_ptr_data;

    if (sjo->jo_ptr.jp_state == json_ptr::match_state_t::DONE) {
        sjo->sjo_type = SQLITE3_TEXT;
        sjo->sjo_str = std::string((char*) stringVal, len);
    } else {
        sjo->jo_ptr_error_code = yajl_gen_string(gen, stringVal, len);
    }

    return sjo->jo_ptr_error_code == yajl_gen_status_ok;
}

static int
gen_handle_number(void* ctx, const char* numval, size_t numlen)
{
    sql_json_op* sjo = (sql_json_op*) ctx;
    yajl_gen gen = (yajl_gen) sjo->jo_ptr_data;

    if (sjo->jo_ptr.jp_state == json_ptr::match_state_t::DONE) {
        auto num_sv = std::string_view{numval, numlen};
        auto scan_int_res = scn::scan_value<int64_t>(num_sv);

        if (scan_int_res && scan_int_res->range().empty()) {
            sjo->sjo_int = scan_int_res->value();
            sjo->sjo_type = SQLITE_INTEGER;
        } else {
            auto scan_float_res = scn::scan_value<double>(num_sv);

            if (scan_float_res && scan_float_res->range().empty()) {
                sjo->sjo_float = scan_float_res->value();
                sjo->sjo_type = SQLITE_FLOAT;
            } else {
                // Out of range for a double, like 1e999, so hand back the
                // number as it was written.
                sjo->sjo_str = std::string(numval, numlen);
                sjo->sjo_type = SQLITE3_TEXT;
            }
        }
    } else {
        sjo->jo_ptr_error_code = yajl_gen_number(gen, numval, numlen);
    }

    return sjo->jo_ptr_error_code == yajl_gen_status_ok;
}

static void
sql_jget(sqlite3_context* context, int argc, sqlite3_value** argv)
{
    if (argc < 2) {
        sqlite3_result_error(context, "expecting JSON value and pointer", -1);
        return;
    }

    if (sqlite3_value_type(argv[0]) == SQLITE_NULL) {
        null_or_default(context, argc, argv);
        return;
    }

    const auto json_in = from_sqlite<string_fragment>()(argc, argv, 0);

    if (sqlite3_value_type(argv[1]) == SQLITE_NULL) {
        sqlite3_result_text(
            context, json_in.data(), json_in.length(), SQLITE_TRANSIENT);
        return;
    }

    const char* ptr_in = (const char*) sqlite3_value_text(argv[1]);
    json_ptr jp(ptr_in);
    sql_json_op jo(jp);
    unsigned char* err;
    yajlpp_gen gen;

    yajl_gen_config(gen, yajl_gen_beautify, false);

    jo.jo_ptr_callbacks = json_op::gen_callbacks;
    jo.jo_ptr_callbacks.yajl_null = gen_handle_null;
    jo.jo_ptr_callbacks.yajl_boolean = gen_handle_boolean;
    jo.jo_ptr_callbacks.yajl_string = gen_handle_string;
    jo.jo_ptr_callbacks.yajl_number = gen_handle_number;
    jo.jo_ptr_data = gen.get_handle();

    auto handle = yajlpp::alloc_handle(&json_op::ptr_callbacks, &jo);
    switch (yajl_parse(handle.in(), json_in.udata(), json_in.length())) {
        case yajl_status_error: {
            err = yajl_get_error(
                handle.in(), 1, json_in.udata(), json_in.length());
            auto um = lnav::console::user_message::error("invalid JSON")
                          .with_reason((const char*) err)
                          .move();

            to_sqlite(context, um);
            yajl_free_error(handle.in(), err);
            return;
        }
        case yajl_status_client_canceled:
            if (jo.jo_ptr.jp_state
                == json_ptr::match_state_t::ERR_INVALID_ESCAPE)
            {
                sqlite3_result_error(
                    context, jo.jo_ptr.error_msg().c_str(), -1);
            } else {
                null_or_default(context, argc, argv);
            }
            return;
        default:
            break;
    }

    switch (yajl_complete_parse(handle.in())) {
        case yajl_status_error: {
            err = yajl_get_error(
                handle.in(), 1, json_in.udata(), json_in.length());
            auto um = lnav::console::user_message::error("invalid JSON")
                          .with_reason((const char*) err)
                          .move();

            to_sqlite(context, um);
            yajl_free_error(handle.in(), err);
            return;
        }
        case yajl_status_client_canceled:
            if (jo.jo_ptr.jp_state
                == json_ptr::match_state_t::ERR_INVALID_ESCAPE)
            {
                sqlite3_result_error(
                    context, jo.jo_ptr.error_msg().c_str(), -1);
            } else {
                null_or_default(context, argc, argv);
            }
            return;
        default:
            break;
    }

    switch (jo.sjo_type) {
        case SQLITE3_TEXT:
            to_sqlite(context, jo.sjo_str);
            return;
        case SQLITE_NULL:
            sqlite3_result_null(context);
            return;
        case SQLITE_INTEGER:
            sqlite3_result_int64(context, jo.sjo_int);
            return;
        case SQLITE_FLOAT:
            sqlite3_result_double(context, jo.sjo_float);
            return;
    }

    const auto result = gen.to_string_fragment();

    if (result.empty()) {
        null_or_default(context, argc, argv);
        return;
    }

    sqlite3_result_text(
        context, result.data(), result.length(), SQLITE_TRANSIENT);
#ifdef HAVE_SQLITE3_VALUE_SUBTYPE
    sqlite3_result_subtype(context, JSON_SUBTYPE);
#endif
}

struct concat_context {
    concat_context(yajl_gen gen_handle) : cc_gen_handle(gen_handle) {}

    yajl_gen cc_gen_handle;
    int cc_depth{0};
};

static int
concat_gen_null(void* ctx)
{
    auto* cc = static_cast<concat_context*>(ctx);

    if (cc->cc_depth > 0) {
        return yajl_gen_null(cc->cc_gen_handle) == yajl_gen_status_ok;
    }

    return 1;
}

static int
concat_gen_boolean(void* ctx, int val)
{
    auto* cc = static_cast<concat_context*>(ctx);

    return yajl_gen_bool(cc->cc_gen_handle, val) == yajl_gen_status_ok;
}

static int
concat_gen_number(void* ctx, const char* val, size_t len)
{
    auto* cc = static_cast<concat_context*>(ctx);

    return yajl_gen_number(cc->cc_gen_handle, val, len) == yajl_gen_status_ok;
}

static int
concat_gen_string(void* ctx,
                  const unsigned char* val,
                  size_t len,
                  yajl_string_props_t*)
{
    auto* cc = static_cast<concat_context*>(ctx);

    return yajl_gen_string(cc->cc_gen_handle, val, len) == yajl_gen_status_ok;
}

static int
concat_gen_start_map(void* ctx)
{
    auto* cc = static_cast<concat_context*>(ctx);

    cc->cc_depth += 1;
    return yajl_gen_map_open(cc->cc_gen_handle) == yajl_gen_status_ok;
}

static int
concat_gen_end_map(void* ctx)
{
    auto* cc = static_cast<concat_context*>(ctx);

    cc->cc_depth -= 1;
    return yajl_gen_map_close(cc->cc_gen_handle) == yajl_gen_status_ok;
}

static int
concat_gen_map_key(void* ctx,
                   const unsigned char* key,
                   size_t len,
                   yajl_string_props_t* props)
{
    auto* cc = static_cast<concat_context*>(ctx);

    return yajl_gen_string(cc->cc_gen_handle, key, len) == yajl_gen_status_ok;
}

static int
concat_gen_start_array(void* ctx)
{
    auto* cc = static_cast<concat_context*>(ctx);

    cc->cc_depth += 1;
    if (cc->cc_depth == 1) {
        return 1;
    }
    return yajl_gen_array_open(cc->cc_gen_handle) == yajl_gen_status_ok;
}

static int
concat_gen_end_array(void* ctx)
{
    auto* cc = static_cast<concat_context*>(ctx);

    cc->cc_depth -= 1;
    if (cc->cc_depth == 0) {
        return 1;
    }
    return yajl_gen_array_close(cc->cc_gen_handle) == yajl_gen_status_ok;
}

static void
concat_gen_elements(yajl_gen gen, const unsigned char* text, size_t len)
{
    yajl_callbacks callbacks = {nullptr};
    concat_context cc{gen};

    callbacks.yajl_null = concat_gen_null;
    callbacks.yajl_boolean = concat_gen_boolean;
    callbacks.yajl_number = concat_gen_number;
    callbacks.yajl_string = concat_gen_string;
    callbacks.yajl_start_map = concat_gen_start_map;
    callbacks.yajl_end_map = concat_gen_end_map;
    callbacks.yajl_map_key = concat_gen_map_key;
    callbacks.yajl_start_array = concat_gen_start_array;
    callbacks.yajl_end_array = concat_gen_end_array;

    auto handle = yajlpp::alloc_handle(&callbacks, &cc);
    yajl_config(handle, yajl_allow_comments, 1);
    if (yajl_parse(handle, (const unsigned char*) text, len) != yajl_status_ok
        || yajl_complete_parse(handle) != yajl_status_ok)
    {
        std::unique_ptr<unsigned char, decltype(&free)> err_msg(
            yajl_get_error(handle, 1, (const unsigned char*) text, len), free);

        throw sqlite_func_error("Invalid JSON: {}",
                                (const char*) err_msg.get());
    }
}

static json_string
json_concat(std::optional<const char*> json_in,
            const std::vector<sqlite3_value*>& values)
{
    yajlpp_gen gen;

    yajl_gen_config(gen, yajl_gen_beautify, false);

    {
        yajlpp_array array(gen);

        if (json_in) {
            concat_gen_elements(gen,
                                (const unsigned char*) json_in.value(),
                                strlen(json_in.value()));
        }

        for (auto* const val : values) {
            switch (sqlite3_value_type(val)) {
                case SQLITE_NULL:
                    array.gen();
                    break;
                case SQLITE_INTEGER:
                    array.gen(sqlite3_value_int64(val));
                    break;
                case SQLITE_FLOAT:
                    gen_json_real(gen, sqlite3_value_double(val));
                    break;
                case SQLITE3_TEXT: {
                    const auto* text_val = sqlite3_value_text(val);

#ifdef HAVE_SQLITE3_VALUE_SUBTYPE
                    if (sqlite3_value_subtype(val) == JSON_SUBTYPE) {
                        concat_gen_elements(
                            gen, text_val, strlen((const char*) text_val));
                        break;
                    }
#endif
                    array.gen((const char*) text_val);
                    break;
                }
                default:
                    // A BLOB has no JSON representation.
                    array.gen();
                    break;
            }
        }
    }

    return json_string(gen);
}

#if 0
static flattened_json_string
sql_flatten_json_object(string_fragment sf)
{
    yajlpp_gen gen;

    {
        json_ptr jp("/");
        json_op jo(jp);
        auto_mem<yajl_handle_t> handle(yajl_free);

        jo.jo_ptr_data = gen.get_handle();
        yajl_gen_config(gen, yajl_gen_beautify, false);
        handle.reset(yajl_alloc(&json_op::gen_callbacks, nullptr, &jo));
        switch (yajl_parse(
            handle.in(), (const unsigned char*) sf.data(), sf.length())) {
            case yajl_status_error:
            case yajl_status_client_canceled:
                throw yajlpp_error(handle.in(), sf.data(), sf.length());
            case yajl_status_ok:
                break;
        }
        switch (yajl_complete_parse(handle.in())) {
            case yajl_status_error:
            case yajl_status_client_canceled:
                throw yajlpp_error(handle.in(), sf.data(), sf.length());
            case yajl_status_ok:
                break;
        }
    }

    auto result = gen.to_string_fragment();
    if (!result.startswith("{") || !result.endswith("}")) {
        throw std::runtime_error(
            "flatten_json_object() requires a JSON object");
    }

    return flattened_json_string(gen);
}
#endif

/**
 * Generate an SQL value as a JSON value.  Values that JSON cannot represent,
 * a BLOB or a non-finite real, become null so that the output is still
 * well-formed.
 */
void
gen_sql_value(yajl_gen gen, sqlite3_value* val)
{
    switch (sqlite3_value_type(val)) {
        case SQLITE3_TEXT: {
            const auto* value = (const char*) sqlite3_value_text(val);
#ifdef HAVE_SQLITE3_VALUE_SUBTYPE
            if (sqlite3_value_subtype(val) == JSON_SUBTYPE) {
                yajl_gen_number(gen, value, strlen(value));
                return;
            }
#endif
            yajl_gen_string(gen, (const unsigned char*) value, strlen(value));
            return;
        }
        case SQLITE_INTEGER: {
            const auto* value = (const char*) sqlite3_value_text(val);

            yajl_gen_number(gen, value, strlen(value));
            return;
        }
        case SQLITE_FLOAT:
            gen_json_real(gen, sqlite3_value_double(val));
            return;
        default:
            break;
    }

    yajl_gen_null(gen);
}

struct json_agg_context {
    yajl_gen_t* jac_yajl_gen;
};

static void
sql_json_group_object_step(sqlite3_context* context,
                           int argc,
                           sqlite3_value** argv)
{
    if ((argc % 2) == 1) {
        sqlite3_result_error(
            context,
            "Uneven number of arguments to json_group_object(), "
            "expecting key and value pairs",
            -1);
        return;
    }

    auto* jac = (json_agg_context*) sqlite3_aggregate_context(
        context, sizeof(json_agg_context));

    if (jac->jac_yajl_gen == nullptr) {
        jac->jac_yajl_gen = yajl_gen_alloc(nullptr);
        yajl_gen_config(jac->jac_yajl_gen, yajl_gen_beautify, false);

        yajl_gen_map_open(jac->jac_yajl_gen);
    }

    for (int lpc = 0; (lpc + 1) < argc; lpc += 2) {
        if (sqlite3_value_type(argv[lpc]) == SQLITE_NULL) {
            continue;
        }

        const unsigned char* key = sqlite3_value_text(argv[lpc]);

        yajl_gen_string(jac->jac_yajl_gen, key, strlen((const char*) key));

        gen_sql_value(jac->jac_yajl_gen, argv[lpc + 1]);
    }
}

void
sql_json_group_object_final(sqlite3_context* context)
{
    auto* jac = (json_agg_context*) sqlite3_aggregate_context(context, 0);

    if (jac == nullptr) {
        sqlite3_result_text(context, "{}", -1, SQLITE_STATIC);
    } else {
        const unsigned char* buf;
        size_t len;

        yajl_gen_map_close(jac->jac_yajl_gen);
        yajl_gen_get_buf(jac->jac_yajl_gen, &buf, &len);
        sqlite3_result_text(context, (const char*) buf, len, SQLITE_TRANSIENT);
        yajl_gen_free(jac->jac_yajl_gen);
    }
#ifdef HAVE_SQLITE3_VALUE_SUBTYPE
    sqlite3_result_subtype(context, JSON_SUBTYPE);
#endif
}

void
sql_json_group_array_step(sqlite3_context* context,
                          int argc,
                          sqlite3_value** argv)
{
    auto* jac = (json_agg_context*) sqlite3_aggregate_context(
        context, sizeof(json_agg_context));

    if (jac->jac_yajl_gen == nullptr) {
        jac->jac_yajl_gen = yajl_gen_alloc(nullptr);
        yajl_gen_config(jac->jac_yajl_gen, yajl_gen_beautify, false);

        yajl_gen_array_open(jac->jac_yajl_gen);
    }

    for (int lpc = 0; lpc < argc; lpc++) {
        gen_sql_value(jac->jac_yajl_gen, argv[lpc]);
    }
}

static void
sql_json_group_array_final(sqlite3_context* context)
{
    json_agg_context* jac
        = (json_agg_context*) sqlite3_aggregate_context(context, 0);

    if (jac == nullptr) {
        sqlite3_result_text(context, "[]", -1, SQLITE_STATIC);
    } else {
        const unsigned char* buf;
        size_t len;

        yajl_gen_array_close(jac->jac_yajl_gen);
        yajl_gen_get_buf(jac->jac_yajl_gen, &buf, &len);
        sqlite3_result_text(context, (const char*) buf, len, SQLITE_TRANSIENT);
        yajl_gen_free(jac->jac_yajl_gen);
    }
#ifdef HAVE_SQLITE3_VALUE_SUBTYPE
    sqlite3_result_subtype(context, JSON_SUBTYPE);
#endif
}

struct json_object_num_context {
    struct num_value {
        int64_t nv_int{0};
        double nv_real{0.0};
        bool nv_is_real{false};
    };

    using obj_map = std::map<string_key, num_value>;

    bool initialized{true};
    obj_map counts;
    ArenaAlloc::Alloc<char> alloc;

    num_value& operator[](string_key key)
    {
        auto iter = this->counts.find(key);
        if (iter == this->counts.end()) {
            key = key.to_owned(this->alloc);
            iter = this->counts.emplace(key, num_value{}).first;
        }

        return iter->second;
    }

    json_string to_json() const
    {
        yajlpp_gen gen;
        {
            yajlpp_map root(gen);

            for (const auto& [key, value] : this->counts) {
                root.gen(key);
                if (value.nv_is_real) {
                    gen_json_real(gen, value.nv_real);
                } else {
                    root.gen(value.nv_int);
                }
            }
        }

        return json_string(gen);
    }
};

/**
 * The state of json_value_stats(): how many values, their counts by the keys
 * given after the limit (nested, a level per key), and the values themselves.
 * Without a limit every value is counted exactly.  With one, at most
 * VALUE_STATS_SLOTS_PER_LIMIT * limit are kept, by Filtered Space-Saving
 * (Homem and Carvalho, 2010).  Until the slots are full, every value gets one,
 * so the counts are exact while there are no more distinct values than slots.
 * After that, a value without a slot is first counted in a hashed filter, and
 * only takes the slot with the smallest count once its filter count would be
 * above that count; it starts from its filter count, as its error.  Plain
 * Space-Saving, where a value always took the smallest slot, churned on
 * identifiers: 10,000 unique IDs and 100 slots left every slot at a count of
 * 100, error 99, and a value logged less often than once per 100 messages
 * never kept a slot (2026-11-27).  The filter keeps values seen once out.
 *
 * A value's true count is between count - error and count, and a value
 * without a slot was seen at most the smallest slot's count times (its filter
 * count is never above it).  So only values whose count - error is above that
 * smallest count are returned: the rest can't be told from the ones not kept.
 */
struct json_value_stats_context {
    static constexpr size_t VALUE_STATS_SLOTS_PER_LIMIT = 10;

    /**
     * Counts by the keys, a level per key: a leaf, at the last key, holds a
     * count; any other node, the root included, holds only its children.
     * Every row has the same number of keys, so a node is always one or the
     * other.  A node starts as a leaf with a count of 0 and becomes an inner
     * one when a key below it is first added.
     */
    struct key_node {
        /**
         * Ordered for the output.  Found by a std::string, the row's key
         * copied into a reused buffer: a transparent lookup by the row's
         * string_view (std::less<> or a comparator of our own) took 15%
         * longer over a million rows with libc++ (2026-11-27).
         */
        using children = std::map<std::string, key_node>;

        mapbox::util::variant<int64_t, children> kn_value{int64_t{0}};

        void add(const std::vector<std::string>& keys)
        {
            auto* node = this;
            for (const auto& key : keys) {
                if (!node->kn_value.is<children>()) {
                    node->kn_value = children{};
                }
                auto& kids = node->kn_value.get<children>();
                auto iter = kids.find(key);
                if (iter == kids.end()) {
                    iter = kids.emplace(key, key_node{}).first;
                }
                node = &iter->second;
            }
            node->kn_value.get<int64_t>() += 1;
        }

        void gen(yajl_gen gen) const
        {
            this->kn_value.match(
                [&gen](int64_t count) { yajl_gen_integer(gen, count); },
                [&gen](const children& kids) {
                    yajlpp_map root(gen);
                    for (const auto& [key, child] : kids) {
                        root.gen(key);
                        child.gen(gen);
                    }
                });
        }
    };

    struct slot {
        std::string s_text;
        /** The SQLite type of the value when it was first seen. */
        int s_type{SQLITE_TEXT};
        int64_t s_count{0};
        int64_t s_error{0};
        /** Counts by the keys since the value took the slot. */
        key_node s_keys;
        /** Where the slot is in by_count, once it's kept. */
        size_t s_order{0};
    };

    bool initialized{true};
    std::optional<size_t> limit;
    size_t key_count{0};
    int64_t total{0};
    bool evicted{false};
    key_node keys;
    /** A deque, so a slot's text stays put: by_text's keys point into it. */
    std::deque<slot> slots;
    /**
     * The slots by their text, a view of the slot's own: a row's value is
     * looked up by its bytes, and copied only when it's stored.
     */
    std::unordered_map<std::string_view, size_t> by_text;
    /**
     * The slots' counts and indexes, sorted by count, so the smallest is
     * first, and the distinct-count estimate: both only from the first
     * eviction.  Until then every distinct value has a slot, so neither is
     * needed: a source with few values pays for neither.  A count only ever
     * goes up by one (see raise_count()), so a slot keeps its place by
     * swapping with the last slot of its count, without a tree's rebalancing.
     */
    std::vector<std::pair<int64_t, size_t>> by_count;
    std::optional<hll::HyperLogLog> distinct;
    /**
     * Filtered Space-Saving's counts of the values without a slot, by hash:
     * VALUE_STATS_FILTER_PER_SLOT per slot, from the first eviction.  The
     * smallest slot's count, the bar for being returned, ends near total /
     * (slots * this): over 1.2M unique IDs with values at 1% down to 0.1%, 8
     * left it at 1,376 and missed the 0.1% one, 32 at 379 and 128 at 109 found
     * them all, within 2 (2026-11-27, -O2).  32 is 12.8 KB a result.  Fewer
     * evictions made it faster too: 0.10 s for 1M IDs, from 0.23 s.
     */
    static constexpr size_t VALUE_STATS_FILTER_PER_SLOT = 32;
    /**
     * 32 bits: an entry is never above the smallest slot's count, so it only
     * saturates past 4 billion rows, and half the size of an int64_t.
     */
    std::vector<uint32_t> filter;
    /** The row's keys, copied into buffers reused from row to row. */
    std::vector<std::string> key_scratch;

    size_t filter_index(std::string_view text) const
    {
        return std::hash<std::string_view>{}(text) % this->filter.size();
    }

    /** The smallest slot's count, after an eviction: a bound for the rest. */
    int64_t min_count() const { return this->by_count.front().first; }

    /**
     * The last place in by_count, from [start] on, with the count at [start]:
     * galloping, since a run is usually short, but the smallest count's can
     * be most of the slots.
     */
    size_t run_end(size_t start) const
    {
        const auto count = this->by_count[start].first;
        const auto size = this->by_count.size();
        size_t lo = start;
        size_t step = 1;
        while (lo + step < size && this->by_count[lo + step].first == count) {
            lo += step;
            step *= 2;
        }
        // by_count[lo] has the count, by_count[hi] (if there is one) doesn't.
        const auto hi = std::min(lo + step, size);
        const auto after = std::upper_bound(
            this->by_count.begin() + lo + 1,
            this->by_count.begin() + hi,
            count,
            [](int64_t lhs, const auto& rhs) { return lhs < rhs.first; });
        return std::distance(this->by_count.begin(), after) - 1;
    }

    /**
     * Gives slot [index] the count [count], no less than its own, keeping
     * by_count sorted: the slot moves past each run of smaller counts by
     * trading places with the run's last slot.  The counts only go up by
     * one, a hit or an evicted value's successor (the filter's entries are
     * never above the smallest count), so that's one run, usually one swap.
     */
    void raise_count(size_t index, int64_t count)
    {
        auto pos = this->slots[index].s_order;
        while (pos + 1 < this->by_count.size()
               && this->by_count[pos + 1].first < count)
        {
            const auto last = this->run_end(pos + 1);
            std::swap(this->by_count[pos], this->by_count[last]);
            this->slots[this->by_count[pos].second].s_order = pos;
            this->slots[this->by_count[last].second].s_order = last;
            pos = last;
        }
        this->by_count[pos].first = count;
    }

    size_t capacity() const
    {
        return this->limit.value() * VALUE_STATS_SLOTS_PER_LIMIT;
    }

    /**
     * Counts a row's value [frag], of SQLite type [type], under [keys].  The
     * value is the row's bytes, valid only during the step: it's looked up as
     * is, and copied only when it's stored.
     */
    void add(string_fragment frag, int type, const std::vector<std::string>& keys)
    {
        const auto text = frag.to_string_view();
        this->total += 1;
        if (this->key_count > 0) {
            this->keys.add(keys);
        }
        if (this->evicted) {
            this->distinct->add(text.data(), text.size());
        }

        auto iter = this->by_text.find(text);
        size_t index;
        if (iter != this->by_text.end()) {
            index = iter->second;
        } else if (!this->limit || this->slots.size() < this->capacity()) {
            index = this->slots.size();
            this->slots.emplace_back();
            this->slots[index].s_text = std::string(text);
            this->slots[index].s_type = type;
            this->by_text.emplace(this->slots[index].s_text, index);
        } else {
            if (!this->evicted) {
                // The first eviction: until now every distinct value had a
                // slot, so the slots are where the order and the estimate
                // start from.
                this->evicted = true;
                this->distinct.emplace(12);
                this->by_count.reserve(this->slots.size());
                for (size_t lpc = 0; lpc < this->slots.size(); lpc++) {
                    const auto& sl = this->slots[lpc];
                    this->by_count.emplace_back(sl.s_count, lpc);
                    this->distinct->add(sl.s_text.data(), sl.s_text.size());
                }
                std::sort(this->by_count.begin(), this->by_count.end());
                for (size_t lpc = 0; lpc < this->by_count.size(); lpc++) {
                    this->slots[this->by_count[lpc].second].s_order = lpc;
                }
                this->distinct->add(text.data(), text.size());
                this->filter.assign(
                    this->capacity() * VALUE_STATS_FILTER_PER_SLOT, 0);
            }
            auto& filtered = this->filter[this->filter_index(text)];
            if ((int64_t) filtered + 1 <= this->min_count()) {
                // Not seen often enough to be told from the smallest slot's
                // value: only counted in the filter.
                if (filtered < UINT32_MAX) {
                    filtered += 1;
                }
                return;
            }
            // The value with the smallest count gives up its slot, its count
            // kept in its own filter entry, and the new one starts from its
            // filter count, as its error.  Of the slots with the smallest
            // count, it's the one first in by_count.
            index = this->by_count.front().second;
            auto& sl = this->slots[index];
            auto& evicted_filter = this->filter[this->filter_index(sl.s_text)];
            evicted_filter = (uint32_t) std::min<int64_t>(
                std::max<int64_t>(evicted_filter, sl.s_count), UINT32_MAX);
            this->by_text.erase(sl.s_text);
            sl.s_error = filtered;
            sl.s_count = filtered;
            sl.s_text.assign(text.data(), text.size());
            sl.s_type = type;
            sl.s_keys = key_node{};
            this->by_text.emplace(sl.s_text, index);
        }

        auto& sl = this->slots[index];
        sl.s_count += 1;
        if (this->key_count > 0) {
            sl.s_keys.add(keys);
        }
        if (this->evicted) {
            this->raise_count(index, sl.s_count);
        }
    }

    json_string to_json() const
    {
        std::vector<const slot*> top;
        top.reserve(this->slots.size());
        for (const auto& sl : this->slots) {
            // After an eviction, only the values known to be more frequent
            // than any without a slot.
            if (!this->evicted || sl.s_count - sl.s_error > this->min_count()) {
                top.emplace_back(&sl);
            }
        }
        // By the count each is known to have, then the most it could have.
        std::sort(top.begin(), top.end(), [](const slot* lhs, const slot* rhs) {
            const auto lhs_known = lhs->s_count - lhs->s_error;
            const auto rhs_known = rhs->s_count - rhs->s_error;
            if (lhs_known != rhs_known) {
                return lhs_known > rhs_known;
            }
            if (lhs->s_count != rhs->s_count) {
                return lhs->s_count > rhs->s_count;
            }
            return lhs->s_text < rhs->s_text;
        });
        if (this->limit && top.size() > this->limit.value()) {
            top.resize(this->limit.value());
        }

        yajlpp_gen gen;
        yajl_gen_config(gen, yajl_gen_beautify, false);
        {
            yajlpp_map root(gen);

            root.gen("total");
            root.gen(this->total);
            root.gen("exact");
            root.gen(!this->evicted);
            root.gen("distinct");
            if (this->evicted) {
                root.gen((int64_t) std::llround(this->distinct->estimate()));
                // A value not in top was seen at most this many times.
                root.gen("min_count");
                root.gen(this->min_count());
            } else {
                root.gen((int64_t) this->slots.size());
            }
            if (this->key_count > 0) {
                root.gen("keys");
                this->keys.gen(gen);
            }
            root.gen("top");
            {
                yajlpp_array arr(gen);
                for (const auto* sl : top) {
                    yajlpp_map item(gen);

                    item.gen("value");
                    switch (sl->s_type) {
                        case SQLITE_INTEGER: {
                            auto scan_res = scn::scan_value<int64_t>(sl->s_text);
                            if (scan_res) {
                                item.gen(scan_res->value());
                            } else {
                                item.gen(sl->s_text);
                            }
                            break;
                        }
                        case SQLITE_FLOAT: {
                            auto scan_res = scn::scan_value<double>(sl->s_text);
                            if (scan_res) {
                                gen_json_real(gen, scan_res->value());
                            } else {
                                item.gen(sl->s_text);
                            }
                            break;
                        }
                        default:
                            item.gen(sl->s_text);
                            break;
                    }
                    item.gen("count");
                    item.gen(sl->s_count);
                    item.gen("error");
                    item.gen(sl->s_error);
                    if (this->key_count > 0) {
                        item.gen("keys");
                        sl->s_keys.gen(gen);
                    }
                }
            }
        }

        return json_string(gen);
    }
};

static void
sql_json_value_stats_step(sqlite3_context* ctx, int argc, sqlite3_value** argv)
{
    auto& vctx = *(json_value_stats_context*) sqlite3_aggregate_context(
        ctx, sizeof(json_value_stats_context));
    if (!vctx.initialized) {
        new (&vctx) json_value_stats_context();
        if (argc >= 2 && sqlite3_value_type(argv[1]) != SQLITE_NULL) {
            if (sqlite3_value_numeric_type(argv[1]) != SQLITE_INTEGER
                || sqlite3_value_int64(argv[1]) < 1)
            {
                sqlite3_result_error(
                    ctx,
                    "json_value_stats: the limit must be a positive integer "
                    "or NULL for none",
                    -1);
                return;
            }
            vctx.limit = (size_t) sqlite3_value_int64(argv[1]);
        }
        vctx.key_count = argc > 2 ? argc - 2 : 0;
    }
    if (argc < 1 || sqlite3_value_type(argv[0]) == SQLITE_NULL) {
        return;
    }

    auto& keys = vctx.key_scratch;
    keys.resize(vctx.key_count);
    for (size_t lpc = 0; lpc < vctx.key_count; lpc++) {
        const auto* key = (const char*) sqlite3_value_text(argv[2 + lpc]);
        // A NULL key is counted under "", as JSON's keys are strings.
        if (key != nullptr) {
            keys[lpc].assign(key, sqlite3_value_bytes(argv[2 + lpc]));
        } else {
            keys[lpc].clear();
        }
    }
    const auto type = sqlite3_value_type(argv[0]);
    const auto* text = (const char*) sqlite3_value_text(argv[0]);
    vctx.add(string_fragment::from_bytes(text, sqlite3_value_bytes(argv[0])),
             type,
             keys);
}

static void
sql_json_value_stats_final(sqlite3_context* ctx)
{
    auto& vctx = *(json_value_stats_context*) sqlite3_aggregate_context(
        ctx, sizeof(json_value_stats_context));
    if (!vctx.initialized) {
        // No rows: nothing counted, as json_object_count_of() gives "{}".
        static const char EMPTY[]
            = R"({"total":0,"exact":true,"distinct":0,"top":[]})";
        sqlite3_result_text(ctx, EMPTY, -1, SQLITE_STATIC);
#ifdef HAVE_SQLITE3_VALUE_SUBTYPE
        sqlite3_result_subtype(ctx, JSON_SUBTYPE);
#endif
        return;
    }

    to_sqlite(ctx, vctx.to_json());

    vctx.~json_value_stats_context();
}

void
sql_json_object_count_of_step(sqlite3_context* ctx,
                              int argc,
                              sqlite3_value** argv)
{
    auto& jctx = *(json_object_num_context*) sqlite3_aggregate_context(
        ctx, sizeof(json_object_num_context));
    if (!jctx.initialized) {
        new (&jctx) json_object_num_context();
    }
    if (sqlite3_value_type(argv[0]) == SQLITE_NULL) {
        return;
    }
    auto str = from_sqlite<string_key>()(argc, argv, 0);
    jctx[str].nv_int += 1;
}

void
sql_json_object_count_of_final(sqlite3_context* ctx)
{
    auto& jctx = *(json_object_num_context*) sqlite3_aggregate_context(
        ctx, sizeof(json_object_num_context));
    if (!jctx.initialized) {
        sqlite3_result_text(ctx, "{}", -1, SQLITE_STATIC);
#ifdef HAVE_SQLITE3_VALUE_SUBTYPE
        sqlite3_result_subtype(ctx, JSON_SUBTYPE);
#endif
        return;
    }

    to_sqlite(ctx, jctx.to_json());

    jctx.~json_object_num_context();
}

void
sql_json_object_sum_of_step(sqlite3_context* ctx,
                            int argc,
                            sqlite3_value** argv)
{
    auto& jctx = *(json_object_num_context*) sqlite3_aggregate_context(
        ctx, sizeof(json_object_num_context));
    if (!jctx.initialized) {
        new (&jctx) json_object_num_context();
    }
    if (sqlite3_value_type(argv[0]) == SQLITE_NULL) {
        return;
    }
    auto str = from_sqlite<string_key>()(argc, argv, 0);
    auto& nv = jctx[str];
    // Keep an integer sum until a real shows up, then report the real sum.
    switch (sqlite3_value_numeric_type(argv[1])) {
        case SQLITE_INTEGER:
            nv.nv_int += sqlite3_value_int64(argv[1]);
            nv.nv_real += (double) sqlite3_value_int64(argv[1]);
            break;
        case SQLITE_FLOAT:
            nv.nv_is_real = true;
            nv.nv_real += sqlite3_value_double(argv[1]);
            break;
        default:
            break;
    }
}

void
sql_json_object_sum_of_final(sqlite3_context* ctx)
{
    auto& jctx = *(json_object_num_context*) sqlite3_aggregate_context(
        ctx, sizeof(json_object_num_context));
    if (!jctx.initialized) {
        sqlite3_result_text(ctx, "{}", -1, SQLITE_STATIC);
#ifdef HAVE_SQLITE3_VALUE_SUBTYPE
        sqlite3_result_subtype(ctx, JSON_SUBTYPE);
#endif
        return;
    }

    to_sqlite(ctx, jctx.to_json());

    jctx.~json_object_num_context();
}

}  // namespace

int
json_extension_functions(struct FuncDef** basic_funcs,
                         struct FuncDefAgg** agg_funcs)
{
    static struct FuncDef json_funcs[] = {
        sqlite_func_adapter<decltype(&json_concat), json_concat>::builder(
            help_text("json_concat",
                      "Returns an array with the given values concatenated "
                      "onto the end.  "
                      "If the initial value is null, the result will be an "
                      "array with "
                      "the given elements.  If the initial value is an array, "
                      "the result "
                      "will be an array with the given values at the end.  If "
                      "the initial "
                      "value is not null or an array, the result will be an "
                      "array with "
                      "two elements: the initial value and the given value.")
                .sql_function()
                .with_prql_path({"json", "concat"})
                .with_parameter({"json", "The initial JSON value."})
                .with_parameter(
                    help_text("value",
                              "The value(s) to add to the end of the array.")
                        .one_or_more())
                .with_tags({"json"})
                .with_example({
                    "To append the number 4 to null",
                    "SELECT json_concat(NULL, 4)",
                })
                .with_example({
                    "To append 4 and 5 to the array [1, 2, 3]",
                    "SELECT json_concat('[1, 2, 3]', 4, 5)",
                })
                .with_example({
                    "To concatenate two arrays together",
                    "SELECT json_concat('[1, 2, 3]', json('[4, 5]'))",
                }))
            .with_result_subtype(),

        sqlite_func_adapter<decltype(&json_contains), json_contains>::builder(
            help_text("json_contains",
                      "Check if a JSON value contains the given element.")
                .sql_function()
                .with_prql_path({"json", "contains"})
                .with_parameter({"json", "The JSON value to query."})
                .with_parameter(
                    {"value", "The value to look for in the first argument"})
                .with_tags({"json"})
                .with_example({
                    "To test if a JSON array contains the number 4",
                    "SELECT json_contains('[1, 2, 3]', 4)",
                })
                .with_example({
                    "To test if a JSON array contains the string 'def'",
                    "SELECT json_contains('[\"abc\", \"def\"]', 'def')",
                })),

        {
            "jget",
            -1,
            SQLITE_UTF8 | SQLITE_DETERMINISTIC
#ifdef SQLITE_RESULT_SUBTYPE
                | SQLITE_RESULT_SUBTYPE
#endif
            ,
            0,
            sql_jget,
            help_text("jget",
                      "Get the value from a JSON object using a JSON-Pointer.")
                .sql_function()
                .with_prql_path({"json", "get"})
                .with_parameter({"json", "The JSON object to query."})
                .with_parameter(
                    {"ptr", "The JSON-Pointer to lookup in the object."})
                .with_parameter(
                    help_text("default",
                              "The default value if the value was not found")
                        .optional())
                .with_tags({"json"})
                .with_example(
                    {"To get the root of a JSON value", "SELECT jget('1', '')"})
                .with_example({
                    "To get the property named 'b' in a JSON object",
                    "SELECT jget('{ \"a\": 1, \"b\": 2 }', '/b')",
                })
                .with_example({
                    "To get the 'msg' property and return a default if "
                    "it does not exist",
                    "SELECT jget(null, '/msg', 'Hello')",
                }),
        },

#if 0
        sqlite_func_adapter<decltype(&sql_flatten_json_object),
                            sql_flatten_json_object>::
            builder(help_text("flatten_json_object", "hello")
                        .sql_function()
                        .with_parameter({"json", "The JSON"})),
#endif

        {nullptr},
    };

    static struct FuncDefAgg json_agg_funcs[] = {
        {
            "json_group_object",
            -1,
            SQLITE_UTF8 | SQLITE_DETERMINISTIC
#ifdef SQLITE_RESULT_SUBTYPE
                | SQLITE_RESULT_SUBTYPE
#endif
            ,
            0,
            sql_json_group_object_step,
            sql_json_group_object_final,
            help_text("json_group_object")
                .sql_function()
                .with_prql_path({"json", "group_object"})
                .with_summary(
                    "Collect the given values from a query into a JSON object")
                .with_parameter(
                    help_text("name", "The property name for the value"))
                .with_parameter(
                    help_text("value", "The value to add to the object")
                        .one_or_more())
                .with_tags({"json"})
                .with_example({"To create an object from arguments",
                               "SELECT json_group_object('a', 1, 'b', 2)"})
                .with_example({
                    "To create an object from a pair of columns",
                    "SELECT json_group_object(column1, column2) FROM "
                    "(VALUES ('a', 1), ('b', 2))",
                }),
        },
        {
            "json_group_array",
            -1,
            SQLITE_UTF8 | SQLITE_DETERMINISTIC
#ifdef SQLITE_RESULT_SUBTYPE
                | SQLITE_RESULT_SUBTYPE
#endif
            ,
            0,
            sql_json_group_array_step,
            sql_json_group_array_final,
            help_text("json_group_array")
                .sql_function()
                .with_prql_path({"json", "group_array"})
                .with_summary(
                    "Collect the given values from a query into a JSON array")
                .with_parameter(
                    help_text("value", "The values to append to the array")
                        .one_or_more())
                .with_tags({"json"})
                .with_example({
                    "To create an array from arguments",
                    "SELECT json_group_array('one', 2, 3.4)",
                })
                .with_example({
                    "To create an array from a column of values",
                    "SELECT json_group_array(column1) FROM (VALUES "
                    "(1), (2), (3))",
                }),
        },

        {
            "json_object_count_of",
            1,
            SQLITE_UTF8 | SQLITE_DETERMINISTIC

#ifdef SQLITE_RESULT_SUBTYPE
                | SQLITE_RESULT_SUBTYPE
#endif
            ,
            0,
            sql_json_object_count_of_step,
            sql_json_object_count_of_final,
            help_text("json_object_count_of")
                .sql_function()
                .with_prql_path({"json", "object_count_of"})
                .with_summary(
                    "Count the number of times the argument has been seen")
                .with_parameter({"value", "The value to count in the object"})
                .with_example({
                    "To count the number of message for each level",
                    "SELECT json_object_count_of(log_level) FROM "
                    "lnav_example_log",
                }),
        },
        {
            "json_value_stats",
            -1,
            SQLITE_UTF8 | SQLITE_DETERMINISTIC

#ifdef SQLITE_RESULT_SUBTYPE
                | SQLITE_RESULT_SUBTYPE
#endif
            ,
            0,
            sql_json_value_stats_step,
            sql_json_value_stats_final,
            help_text("json_value_stats")
                .sql_function()
                .with_prql_path({"json", "value_stats"})
                .with_summary(
                    "Count the values seen, and the most common ones, as a "
                    "JSON object, optionally by keys")
                .with_parameter({"value", "The value to count"})
                .with_parameter(
                    help_text("limit",
                              "How many of the most common values to return.  "
                              "At most ten times this many are kept while "
                              "counting, so the counts are exact unless there "
                              "are more distinct values than that.  Then exact "
                              "is false, distinct is an estimate, each value's "
                              "count is at most its error too high, and only "
                              "values seen more often than min_count, the most "
                              "a value not returned was seen, are returned.  "
                              "NULL or none for every value, counted exactly.")
                        .optional())
                .with_parameter(
                    help_text("key",
                              "Keys to count the values by, such as a time "
                              "bucket: a level of nested objects each in the "
                              "result's keys, for all the values and for each "
                              "returned one")
                        .zero_or_more())
                .with_tags({"json"})
                .with_example({
                    "To count the levels of the messages, exactly",
                    "SELECT json_value_stats(log_level) FROM lnav_example_log",
                })
                .with_example({
                    "To get the three most common levels and their counts by "
                    "hour",
                    "SELECT json_value_stats(log_level, 3, "
                    "strftime('%H', log_time)) FROM lnav_example_log",
                }),
        },
        {
            "json_object_sum_of",
            2,
            SQLITE_UTF8 | SQLITE_DETERMINISTIC

#ifdef SQLITE_RESULT_SUBTYPE
                | SQLITE_RESULT_SUBTYPE
#endif
            ,
            0,
            sql_json_object_sum_of_step,
            sql_json_object_sum_of_final,
            help_text("json_object_sum_of")
                .sql_function()
                .with_prql_path({"json", "object_sum_of"})
                .with_summary("Sum values for an associated identifier")
                .with_parameter({"id", "The identifier to track"})
                .with_parameter({"value", "The value to sum"}),
        },

        {nullptr},
    };

    *basic_funcs = json_funcs;
    *agg_funcs = json_agg_funcs;

    return SQLITE_OK;
}
