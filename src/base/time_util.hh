/**
 * Copyright (c) 2020, Timothy Stack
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
 */

#ifndef lnav_time_util_hh
#define lnav_time_util_hh

#include <chrono>
#include <cstdint>
#include <string>

#include <inttypes.h>
#include <string.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>

#include "date/date.h"
#include "date/tz.h"

inline std::chrono::microseconds
to_us(const timeval& tv)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::seconds{tv.tv_sec})
        + std::chrono::microseconds{tv.tv_usec};
}

inline std::chrono::microseconds
to_us(const timespec& ts)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::seconds{ts.tv_sec})
        + std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::nanoseconds{ts.tv_nsec});
}

namespace lnav {

using time64_t = uint64_t;

inline std::chrono::nanoseconds
ns_since(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - start);
}

/** Adds the time from its construction to its destruction to [dst]. */
struct scoped_ns {
    explicit scoped_ns(std::chrono::nanoseconds& dst) : sn_dst(dst) {}
    scoped_ns(const scoped_ns&) = delete;
    scoped_ns& operator=(const scoped_ns&) = delete;
    ~scoped_ns() { this->sn_dst += ns_since(this->sn_start); }

    std::chrono::nanoseconds& sn_dst;
    std::chrono::steady_clock::time_point sn_start{
        std::chrono::steady_clock::now()};
};

ssize_t strftime_rfc3339(char* buffer,
                         size_t buffer_size,
                         const struct tm& tm,
                         std::chrono::microseconds micros,
                         char sep = ' ');

ssize_t strftime_rfc3339(char* buffer,
                         size_t buffer_size,
                         std::chrono::microseconds micros,
                         char sep = ' ');

std::string to_rfc3339_string(std::chrono::microseconds micros, char sep = ' ');

inline std::string
to_rfc3339_string(timeval tv, char sep = ' ')
{
    return to_rfc3339_string(to_us(tv), sep);
}

/**
 * Format a time that is in lnav's local-time representation as an RFC 3339
 * timestamp that includes the UTC offset of the current time zone, so that
 * the result refers to the same instant when it is parsed in another zone.
 */
std::string to_rfc3339_zoned_string(std::chrono::microseconds micros,
                                    char sep = ' ');

date::sys_info sys_time_to_info(date::sys_seconds secs);

date::local_info local_time_to_info(date::local_seconds secs);

date::sys_seconds to_sys_time(date::local_seconds secs);

date::local_seconds to_local_time(date::sys_seconds secs);

struct duration_hasher {
    template<class D>
    std::size_t operator()(const D& d) const
    {
        return std::hash<uint64_t>()(d.count());
    }
};

}  // namespace lnav

tm* secs2tm(lnav::time64_t tim, tm* res);
/**
 * Convert the time stored in a 'tm' struct into epoch time.
 *
 * @param t The 'tm' structure to convert to epoch time.
 * @return The given time in seconds since the epoch.
 */
time_t tm2sec(const tm* t);
void secs2wday(const timeval& tv, tm* res);

time_t convert_log_time_to_local(time_t value);

constexpr lnav::time64_t MAX_TIME_T = 4000000000LL;

enum exttm_bits_t {
    ETB_YEAR_SET,
    ETB_MONTH_SET,
    ETB_DAY_SET,
    ETB_YDAY_SET,
    ETB_HOUR_SET,
    ETB_MINUTE_SET,
    ETB_SECOND_SET,
    ETB_MACHINE_ORIENTED,
    ETB_EPOCH_TIME,
    ETB_ELAPSED_TIME,
    ETB_SUB_NOT_IN_FORMAT,
    ETB_MILLIS_SET,
    ETB_MICROS_SET,
    ETB_NANOS_SET,
    ETB_ZONE_SET,
    ETB_Z_FOR_UTC,
    ETB_Z_COLON,
    ETB_Z_IS_UTC,
    ETB_Z_IS_GMT,
};

enum exttm_flags_t {
    ETF_YEAR_SET = (1UL << ETB_YEAR_SET),
    ETF_MONTH_SET = (1UL << ETB_MONTH_SET),
    ETF_DAY_SET = (1UL << ETB_DAY_SET),
    ETF_YDAY_SET = (1UL << ETB_YDAY_SET),
    ETF_HOUR_SET = (1UL << ETB_HOUR_SET),
    ETF_MINUTE_SET = (1UL << ETB_MINUTE_SET),
    ETF_SECOND_SET = (1UL << ETB_SECOND_SET),
    ETF_MACHINE_ORIENTED = (1UL << ETB_MACHINE_ORIENTED),
    ETF_EPOCH_TIME = (1UL << ETB_EPOCH_TIME),
    ETF_ELAPSED_TIME = (1UL << ETB_ELAPSED_TIME),
    ETF_SUB_NOT_IN_FORMAT = (1UL << ETB_SUB_NOT_IN_FORMAT),
    ETF_MILLIS_SET = (1UL << ETB_MILLIS_SET),
    ETF_MICROS_SET = (1UL << ETB_MICROS_SET),
    ETF_NANOS_SET = (1UL << ETB_NANOS_SET),
    ETF_ZONE_SET = (1UL << ETB_ZONE_SET),
    ETF_Z_FOR_UTC = (1UL << ETB_Z_FOR_UTC),
    ETF_Z_COLON = (1UL << ETB_Z_COLON),
    ETF_Z_IS_UTC = (1UL << ETB_Z_IS_UTC),
    ETF_Z_IS_GMT = (1UL << ETB_Z_IS_GMT),
};

struct exttm {
    static exttm from_tv(const timeval& tv);

    tm et_tm{};
    int32_t et_nsec{0};
    lnav::time64_t et_elapsed{0};
    uint32_t et_flags{0};
    long et_gmtoff{0};
    long et_orig_gmtoff{0};

    exttm() { memset(&this->et_tm, 0, sizeof(this->et_tm)); }

    bool operator==(const exttm& other) const
    {
        return memcmp(this, &other, sizeof(exttm)) == 0;
    }

    /**
     * Fill in the fields that a parse did not set from the given base time.
     * A parse reports what it touched through et_flags, so only the gaps need
     * to be filled and a fully-specified timestamp needs nothing.
     */
    void fill_from_base(const exttm& base);

    timeval to_timeval() const;
};

inline bool
operator<(const timeval& left, time_t right)
{
    return left.tv_sec < right;
}

inline bool
operator<(time_t left, const timeval& right)
{
    return left < right.tv_sec;
}

inline bool
operator<(const timeval& left, const timeval& right)
{
    return left.tv_sec < right.tv_sec
        || ((left.tv_sec == right.tv_sec) && (left.tv_usec < right.tv_usec));
}

inline bool
operator<=(const timeval& left, const timeval& right)
{
    return left.tv_sec < right.tv_sec
        || ((left.tv_sec == right.tv_sec) && (left.tv_usec <= right.tv_usec));
}

inline bool
operator!=(const timeval& left, const timeval& right)
{
    return left.tv_sec != right.tv_sec || left.tv_usec != right.tv_usec;
}

inline bool
operator==(const timeval& left, const timeval& right)
{
    return left.tv_sec == right.tv_sec && left.tv_usec == right.tv_usec;
}

inline timeval
operator-(const timeval& lhs, const timeval& rhs)
{
    timeval diff;

    timersub(&lhs, &rhs, &diff);
    return diff;
}

inline timeval
operator+(const timeval& lhs, const timeval& rhs)
{
    timeval retval;

    timeradd(&lhs, &rhs, &retval);
    return retval;
}

inline bool
operator==(const timespec& left, const timespec& right)
{
    return left.tv_sec == right.tv_sec && left.tv_nsec == right.tv_nsec;
}

typedef int64_t mstime_t;

inline mstime_t
to_mstime(const timeval& tv)
{
    return tv.tv_sec * 1000ULL + tv.tv_usec / 1000ULL;
}

inline mstime_t
getmstime()
{
    timeval tv;

    gettimeofday(&tv, nullptr);

    return to_mstime(tv);
}

inline timeval
current_timeval()
{
    timeval retval;

    gettimeofday(&retval, nullptr);

    return retval;
}

inline timespec
current_timespec()
{
    timespec retval;

    clock_gettime(CLOCK_REALTIME, &retval);

    return retval;
}

inline time_t
day_num(time_t ti)
{
    return ti / (24 * 60 * 60);
}

inline time_t
hour_num(time_t ti)
{
    return ti / (60 * 60);
}

struct time_range {
    std::chrono::microseconds tr_begin;
    std::chrono::microseconds tr_end;

    static time_range unbounded()
    {
        return {
            std::chrono::microseconds::zero(),
            std::chrono::microseconds::max(),
        };
    }

    static constexpr time_range invalid()
    {
        return {
            std::chrono::microseconds::max(),
            std::chrono::microseconds::zero(),
        };
    }

    void invalidate()
    {
        this->tr_begin = std::chrono::microseconds::max();
        this->tr_end = std::chrono::microseconds::zero();
    }

    bool has_lower_bound() const
    {
        return this->tr_begin != std::chrono::microseconds::zero();
    }

    bool has_upper_bound() const
    {
        return this->tr_end != std::chrono::microseconds::max();
    }

    bool has_bounds() const
    {
        return this->has_lower_bound() || this->has_upper_bound();
    }

    bool operator<(const time_range& rhs) const
    {
        return this->tr_begin < rhs.tr_begin;
    }

    time_range& operator|=(const time_range& rhs);

    bool contains_inclusive(const std::chrono::microseconds& tv) const;

    void extend_to(const std::chrono::microseconds& tv);
    std::chrono::microseconds duration() const;

    /**
     * Replace both ends with the result of the given function.  An invalid
     * range is left as is.
     */
    template<typename F>
    void apply(F&& func)
    {
        if (this->tr_begin > this->tr_end) {
            return;
        }
        this->tr_begin = func(this->tr_begin);
        this->tr_end = func(this->tr_end);
    }
};

template<typename T>
time_t
to_time_t(T dur)
{
    return static_cast<time_t>(
        std::chrono::ceil<std::chrono::seconds>(dur).count());
}

inline timeval
to_timeval(std::chrono::microseconds us)
{
    return {
        static_cast<decltype(timeval::tv_usec)>(
            std::chrono::duration_cast<std::chrono::seconds>(us).count()),
        static_cast<decltype(timeval::tv_usec)>(
            us.count()
            % std::chrono::duration_cast<std::chrono::microseconds>(
                  std::chrono::seconds{1})
                  .count()),
    };
}

#endif
