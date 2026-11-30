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
 */

#include <assert.h>
#include <locale.h>

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/lnav_util.hh"
#include "base/date_time_scanner.hh"
#include "config.h"
#include "doctest/doctest.h"
#include "lnav_config.hh"
#include "ptimec.hh"

static const char* GOOD_TIMES[] = {
    "2023-001T00:59:36.208491Z",
    "2023-200T00:59:36.208491Z",
    "2023-08-11T00:59:36.208491Z",
    "09/Aug/2023:21:41:44 +0000",
    "2022-08-27T17:22:01.694554+03:00",
    "2022-08-27T17:22:01.694554+0300",
    "2022-08-27T17:22:01.694554+00:00",
    "2022-08-27T17:22:01.694554+0000",
    "2022-08-27T17:22:01.694554Z",
    "2022-08-27 17:22:01.694554 UTC",
    "2022-08-27 17:22:01.694554 GMT",
    "2017 May 08 Mon 18:57:57.578",
    "May 01 00:00:01",
    "May 10 12:00:01",
    "2014-02-11 16:12:34",
    "2014-02-11 16:12:34.123",
    "05/18/2018 12:00:53 PM",
    "05/18/2018 12:00:53 AM",
};

static const char* BAD_TIMES[] = {
    "1-2-3 1:2:3",

    "2013-22-01 12:01:22",
    "2013-00-01 12:01:22",

    "@4000000043",
};

TEST_CASE("numeric timezone offsets")
{
    for (const auto* zone : {"-root-INFO", "-RedisUtils-INFO", "+0a00",
                             "+01b0", "+010c", "+a100", "+24:00",
                             "+0060", "-00:60", "+010", "+01:0"})
    {
        exttm tm{};
        off_t off = 0;
        CAPTURE(doctest::String(zone));
        CHECK_FALSE(ptime_z(&tm, zone, off, strlen(zone)));
        CHECK(off == 0);
        CHECK((tm.et_flags & ETF_ZONE_SET) == 0);
    }

    for (const auto* zone : {"+0100", "+01:00", "-0500", "-05:00",
                             "+2359", "-23:59", "Z"})
    {
        exttm tm{};
        off_t off = 0;
        CAPTURE(doctest::String(zone));
        REQUIRE(ptime_z(&tm, zone, off, strlen(zone)));
        CHECK(off == strlen(zone));
        const auto expected = zone[0] == 'Z' ? 0
            : zone[1] == '2' ? 86340
            : zone[0] == '+' ? 3600 : 18000;
        CHECK(tm.et_gmtoff == (zone[0] == '-' ? -expected : expected));
        CHECK((tm.et_flags & ETF_ZONE_SET) != 0);
    }
}

TEST_CASE("logger names after milliseconds are not timezone offsets")
{
    setenv("TZ", "UTC", 1);
    lnav_config.lc_log_date_time.c_zoned_to_local = false;
    for (const auto* ts : {
             "2026-10-22 05:17:14,750-root-INFO request_process_1",
             "2026-10-22 05:17:14,958-RedisUtils-INFO feedback_process_1"})
    {
        date_time_scanner dts;
        exttm tm{};
        timeval tv{};
        CAPTURE(doctest::String(ts));
        const auto* end = dts.scan(ts, strlen(ts), nullptr, &tm, tv);
        REQUIRE(end != nullptr);
        CHECK(end == ts + strlen("2026-10-22 05:17:14,750"));
        CHECK((tm.et_flags & ETF_ZONE_SET) == 0);
        CHECK(tm.et_tm.tm_hour == 5);
        CHECK(tm.et_tm.tm_min == 17);
        CHECK(tm.et_tm.tm_sec == 14);
    }
}

TEST_CASE("date_time_scanner")
{
    setenv("TZ", "UTC", 1);

    lnav_config.lc_log_date_time.c_zoned_to_local = false;

    {
        const char* ts = "90694.142083";
        const char* fmt[] = {
            "%E.%f",
            nullptr,
        };
        date_time_scanner dts;
        exttm tm;
        timeval tv;

        secs2tm(1428721664, &tm.et_tm);
        dts.set_base_time(std::chrono::seconds{1428721664}, tm.et_tm);
        const auto* ts_end = dts.scan(ts, strlen(ts), fmt, &tm, tv);
        CHECK(ts_end != nullptr);
        CHECK(ts_end - ts == 12);
    }

    {
        static const char* ts = "Mar-18 21:41:15";
        exttm tm;
        off_t off = 0;
        ssize_t len = strlen(ts);

        auto rc = ptime_fmt("%b-%d %H:%M:%S", &tm, ts, off, len);
        CHECK(rc);
    }

    {
        const auto sf = string_fragment::from_const("2022-03-02T10:20:30+");
        timeval tv;
        exttm tm;
        date_time_scanner dts;
        const auto* rc = dts.scan(sf.data(), sf.length(), nullptr, &tm, tv);
        auto matched_size = rc - sf.data();
        auto rem = sf.substr(matched_size);
        CHECK(rem == "+");
    }

    {
        const auto sf
            = string_fragment::from_const("2025-04-24T19:51:48.55604564Z");
        timeval tv;
        exttm tm;
        date_time_scanner dts;
        const auto* rc = dts.scan(sf.data(), sf.length(), nullptr, &tm, tv);
        CHECK(rc != nullptr);
        printf("fmt %s\n", PTIMEC_FORMAT_STR[dts.dts_fmt_lock]);
        CHECK((tm.et_flags & ETF_NANOS_SET));

        char ts[64];
        dts.ftime(ts, sizeof(ts), nullptr, tm);

        CHECK(std::string(ts) == std::string("2025-04-24T19:51:48.556045640Z"));
    }

    for (const auto* good_time : GOOD_TIMES) {
        date_time_scanner dts;
        timeval tv;
        exttm tm;
        const char* rc;

        rc = dts.scan(good_time, strlen(good_time), nullptr, &tm, tv);
        CHECK(dts.dts_zoned_to_local == false);
        printf("ret %s %p\n", good_time, rc);
        assert(rc != nullptr);

        char ts[64];

        dts.ftime(ts, sizeof(ts), nullptr, tm);
        printf("fmt %s\n", PTIMEC_FORMATS[dts.dts_fmt_lock].pf_fmt);
        printf("orig %s\n", good_time);
        printf("loop %s\n", ts);
        CHECK(std::string(ts) == std::string(good_time));
    }

    {
        const auto sf
            = string_fragment::from_const("2014-02-11 16:12:34.123.456");
        timeval tv;
        exttm tm;
        date_time_scanner dts;
        const auto* rc = dts.scan(sf.data(), sf.length(), nullptr, &tm, tv);
        CHECK((tm.et_flags & ETF_MILLIS_SET));
        CHECK(std::string(rc) == sf.substr(23).to_string());

        char ts[64];
        dts.ftime(ts, sizeof(ts), nullptr, tm);

        CHECK(std::string(ts) == std::string("2014-02-11 16:12:34.123"));
    }

    {
        const auto sf
            = string_fragment::from_const("2014-02-11 16:12:34.12345Z");
        timeval tv;
        exttm tm;
        date_time_scanner dts;
        const auto* rc = dts.scan(sf.data(), sf.length(), nullptr, &tm, tv);
        printf("fmt %s\n", PTIMEC_FORMAT_STR[dts.dts_fmt_lock]);
        CHECK(rc != nullptr);
        CHECK((tm.et_flags & ETF_MICROS_SET));
        CHECK(*rc == '\0');

        char ts[64];
        dts.ftime(ts, sizeof(ts), nullptr, tm);

        CHECK(std::string(ts) == std::string("2014-02-11 16:12:34.123450Z"));

        {
            const auto feb26 = string_fragment::from_const("Feb 26");
            date_time_scanner dts2;
            exttm tm2;
            timeval tv2;
            dts2.set_base_time(to_us(tv), tm.et_tm);
            CHECK(dts2.scan(feb26.data(), feb26.length(), nullptr, &tm2, tv2)
                  != nullptr);
            CHECK(tm2.et_nsec == 0);
            CHECK(tm2.et_tm.tm_sec == 0);
            CHECK(tm2.et_tm.tm_min == 0);
            CHECK(tm2.et_tm.tm_hour == 0);
        }
    }

    {
        const auto sf
            = string_fragment::from_const("Tue Jul 25 12:01:01 AM UTC 2023");
        timeval tv;
        exttm tm;
        date_time_scanner dts;
        const auto* rc = dts.scan(sf.data(), sf.length(), nullptr, &tm, tv);
        printf("fmt %s\n", PTIMEC_FORMAT_STR[dts.dts_fmt_lock]);
        CHECK(rc != nullptr);
        CHECK((tm.et_flags & ETF_ZONE_SET));
        CHECK((tm.et_flags & ETF_Z_IS_UTC));
        CHECK(*rc == '\0');

        char ts[64];
        dts.ftime(ts, sizeof(ts), nullptr, tm);

        CHECK(std::string(ts)
              == std::string("Tue Jul 25 12:01:01 AM UTC 2023"));
    }

    {
        static const char* OLD_TIME = "05/18/1960 12:00:53 AM";
        date_time_scanner dts;
        timeval tv;
        exttm tm;

        auto rc = dts.scan(OLD_TIME, strlen(OLD_TIME), nullptr, &tm, tv);
        assert(rc != nullptr);
        char ts[64];
        dts.ftime(ts, sizeof(ts), nullptr, tm);
        assert(strcmp(ts, "05/18/1980 12:00:53 AM") == 0);
    }

    {
        date_time_scanner dts;
        timeval tv;

        dts.convert_to_timeval("@40000000433225833b6e1a8c", -1, nullptr, tv);
        assert(tv.tv_sec == 1127359865);
        assert(tv.tv_usec == 997071);

        memset(&tv, 0, sizeof(tv));
        dts.convert_to_timeval("@4000000043322583", -1, nullptr, tv);
        assert(tv.tv_sec == 1127359865);
        assert(tv.tv_usec == 0);
    }

    for (const auto* bad_time : BAD_TIMES) {
        date_time_scanner dts;
        timeval tv;
        exttm tm;

        printf("Checking bad time: %s\n", bad_time);
        assert(dts.scan(bad_time, strlen(bad_time), nullptr, &tm, tv)
               == nullptr);
    }

    {
        const char* en_date = "Jan  1 12:00:00";
        const char* es_date = " 1/Ene/2014:12:00:00 +0000";
        timeval en_tv, es_tv;
        exttm en_tm, es_tm;
        date_time_scanner dts;

        if (setlocale(LC_TIME, "es_ES.UTF-8") != nullptr) {
            CHECK(dts.scan(en_date, strlen(en_date), nullptr, &en_tm, en_tv)
                  != nullptr);
            dts.clear();
            CHECK(dts.scan(es_date, strlen(es_date), nullptr, &es_tm, es_tv)
                  != nullptr);
        }
    }

    {
        const char* en_date = "Jan  1 12:00:00";
        const char* fr_date = "août 19 11:08:37";
        const char* fr_date2 = "nov. 29 20:23:37";
        timeval en_tv, fr_tv;
        exttm en_tm, fr_tm;
        date_time_scanner dts;

        if (setlocale(LC_TIME, "fr_FR.UTF-8") != nullptr) {
            CHECK(dts.scan(en_date, strlen(en_date), nullptr, &en_tm, en_tv)
                  != nullptr);
            dts.clear();
            CHECK(dts.scan(fr_date, strlen(fr_date), nullptr, &fr_tm, fr_tv)
                  != nullptr);
            dts.clear();
            assert(dts.scan(fr_date2, strlen(fr_date), nullptr, &fr_tm, fr_tv)
                   != nullptr);
        }
    }

    {
        const char* ts = "22:46:03.471";
        const char* fmt[] = {
            "%H:%M:%S.%L",
            nullptr,
        };
        char buf[64];
        date_time_scanner dts;
        exttm tm;
        timeval tv;

        const auto* ts_end = dts.scan(ts, strlen(ts), fmt, &tm, tv);
        CHECK(ts_end - ts == 12);
        auto rc = dts.ftime(buf, sizeof(buf), fmt, tm);
        CHECK(rc == 12);
        CHECK(strcmp(ts, buf) == 0);
    }

    {
        const char* epoch_str = "ts 1428721664 ]";
        exttm tm;
        off_t off = 0;

        memset(&tm, 0, sizeof(tm));
        bool rc = ptime_fmt("ts %s ]", &tm, epoch_str, off, strlen(epoch_str));
        CHECK(rc);
        CHECK(tm2sec(&tm.et_tm) == 1428721664);
    }

    {
        const char* epoch_str = "ts 60150c93 ]";
        exttm tm;
        off_t off = 0;

        memset(&tm, 0, sizeof(tm));
        bool rc = ptime_fmt("ts %q ]", &tm, epoch_str, off, strlen(epoch_str));
        assert(rc);
        assert(tm2sec(&tm.et_tm) == 1611992211);

        char buf[32];
        ftime_fmt(buf, sizeof(buf), "ts %q ]", tm);
        assert(strcmp(buf, epoch_str) == 0);
    }

    {
        auto ts = "Jan  1 12:00:00";
        const char* fmt[] = {
            "%b %e %H:%M:%S",
            nullptr,
        };
        char buf[64];
        date_time_scanner dts;
        exttm tm;
        timeval tv;

        const auto* ts_end = dts.scan(ts, strlen(ts), fmt, &tm, tv);
        assert(ts_end - ts == 15);
        auto rc = dts.ftime(buf, sizeof(buf), fmt, tm);
        assert(rc == 15);
        assert(strcmp(ts, buf) == 0);
    }

    {
        const auto* ts = "1743570493000000014";
        const char* fmt[] = {
            "%9",
            nullptr,
        };
        char buf[64];
        date_time_scanner dts;
        exttm tm;
        timeval tv;

        const auto* ts_end = dts.scan(ts, strlen(ts), fmt, &tm, tv);
        assert(ts_end - ts == 19);
        assert(tv.tv_sec == 1743570493);
        assert(tm.et_nsec == 14);
        auto rc = ftime_fmt(buf, sizeof(buf), fmt[0], tm);
        assert(rc == 19);
        assert(strcmp(ts, buf) == 0);
    }

    {
        const auto* ts = "1428634687123";
        const char* fmt[] = {
            "%i",
            nullptr,
        };
        char buf[64];
        date_time_scanner dts;
        exttm tm;
        timeval tv;

        assert(dts.scan(ts, strlen(ts), fmt, &tm, tv) != nullptr);
        auto rc = ftime_fmt(buf, sizeof(buf), fmt[0], tm);
        assert(rc == 13);
        assert(strcmp(ts, buf) == 0);
    }

    {
        const auto* ts = "12345.9";
        const char* fmt[] = {
            "%i.%f",
            nullptr,
        };
        date_time_scanner dts;
        exttm tm;
        timeval tv;

        const auto* ts_end = dts.scan(ts, strlen(ts), fmt, &tm, tv);
        assert(ts_end - ts == 7);
        assert(tv.tv_sec == 12);
        assert(tv.tv_usec == 345900);
        assert(tm.et_flags & ETF_MICROS_SET);
        assert(!(tm.et_flags & ETF_MILLIS_SET));
    }

    {
        const auto* ts = "1428634687123456.789";
        const char* fmt[] = {
            "%6.%f",
            nullptr,
        };
        date_time_scanner dts;
        exttm tm;
        timeval tv;

        assert(dts.scan(ts, strlen(ts), fmt, &tm, tv) != nullptr);
        assert(tm.et_nsec == 123456789);
        assert(tm.et_flags & ETF_NANOS_SET);
    }

    {
        const auto* ts = "90061234567890123";
        const char* fmt[] = {
            "%2",
            nullptr,
        };
        char buf[64];
        date_time_scanner dts;
        exttm tm;
        timeval tv;

        // Relative times are not shifted into the local zone, even past the
        // first day.
        const auto* old_tz = getenv("TZ");
        const auto saved_tz = std::string(old_tz ? old_tz : "");
        setenv("TZ", "America/Los_Angeles", 1);
        tzset();
        const auto* ts_end = dts.scan(ts, strlen(ts), fmt, &tm, tv);
        if (old_tz) {
            setenv("TZ", saved_tz.c_str(), 1);
        } else {
            unsetenv("TZ");
        }
        tzset();

        assert(ts_end - ts == 17);
        assert(tv.tv_sec == 90061);
        assert(tm.et_nsec == 234567890);
        assert(tm.et_tm.tm_mday == 2);
        assert(tm.et_tm.tm_hour == 1);
        assert(tm.et_flags & ETF_NANOS_SET);

        ftime_fmt(buf, sizeof(buf), fmt[0], tm);
        assert(strcmp(buf, "90061234567890000") == 0);
    }

    {
        const char* fmts[] = {"%s", "%i", "%6", "%9", "%2"};

        for (const auto* fmt_str : fmts) {
            const char* fmt[] = {
                fmt_str,
                nullptr,
            };
            date_time_scanner dts;
            exttm tm;
            timeval tv;

            assert(dts.scan("0", 1, fmt, &tm, tv) != nullptr);
            assert(tv.tv_sec == 0);
            assert(dts.scan("x", 1, fmt, &tm, tv) == nullptr);
        }
    }

    {
        const auto* ts = "8-3-2021 7:01:28";
        const char* fmt = "%-d-%-m-%Y %-H:%M:%S";
        exttm tm;
        off_t off = 0;

        bool rc = ptime_fmt(fmt, &tm, ts, off, strlen(ts));
        assert(rc);
        assert(off == (off_t) strlen(ts));
        assert(tm.et_tm.tm_mday == 8);
        assert(tm.et_tm.tm_mon == 2);
        assert(tm.et_tm.tm_hour == 7);

        char buf[64];
        ftime_fmt(buf, sizeof(buf), fmt, tm);
        assert(strcmp(buf, ts) == 0);
    }

    {
        const auto* ts = " 8/ 3/2021  7:01:28";
        const char* fmt = "%_d/%_m/%Y %_H:%M:%S";
        exttm tm;
        off_t off = 0;

        bool rc = ptime_fmt(fmt, &tm, ts, off, strlen(ts));
        assert(rc);
        assert(off == (off_t) strlen(ts));
        assert(tm.et_tm.tm_mday == 8);
        assert(tm.et_tm.tm_mon == 2);
        assert(tm.et_tm.tm_hour == 7);
        assert(tm.et_tm.tm_min == 1);
        assert(tm.et_tm.tm_sec == 28);

        char buf[64];
        ftime_fmt(buf, sizeof(buf), fmt, tm);
        assert(strcmp(buf, ts) == 0);
    }

    {
        const auto* ts = "18/12/2021 17:01:28";
        const char* fmt = "%_d/%_m/%Y %_H:%M:%S";
        exttm tm;
        off_t off = 0;

        bool rc = ptime_fmt(fmt, &tm, ts, off, strlen(ts));
        assert(rc);
        assert(off == (off_t) strlen(ts));
        assert(tm.et_tm.tm_mday == 18);
        assert(tm.et_tm.tm_mon == 11);
        assert(tm.et_tm.tm_hour == 17);

        char buf[64];
        ftime_fmt(buf, sizeof(buf), fmt, tm);
        assert(strcmp(buf, ts) == 0);
    }

    // A space in a format needs to match the no-break spaces that turn up in
    // place of an ASCII one.  Apple separates the time from the AM/PM marker
    // with a NARROW NO-BREAK SPACE, so the whole timestamp is missed without
    // this and the log message gets the current time instead.
    {
        const char* fmt = "%b %e, %Y at %l:%M:%S %p";
        struct {
            const char* sv_name;
            const char* sv_timestamp;
        } variants[] = {
            {"ASCII space", "Mar 10, 2026 at 11:51:40 AM"},
            {"U+00A0 NO-BREAK SPACE",
             "Mar 10, 2026 at 11:51:40\xc2\xa0"
             "AM"},
            {"U+2007 FIGURE SPACE",
             "Mar 10, 2026 at 11:51:40\xe2\x80\x87"
             "AM"},
            {"U+2009 THIN SPACE",
             "Mar 10, 2026 at 11:51:40\xe2\x80\x89"
             "AM"},
            {"U+202F NARROW NO-BREAK SPACE",
             "Mar 10, 2026 at 11:51:40\xe2\x80\xaf"
             "AM"},
        };

        for (const auto& variant : variants) {
            exttm tm;
            off_t off = 0;
            auto len = (ssize_t) strlen(variant.sv_timestamp);

            printf("checking %s\n", variant.sv_name);
            bool rc = ptime_fmt(fmt, &tm, variant.sv_timestamp, off, len);
            CHECK(rc);
            // The whole timestamp is consumed, so a wider space does not
            // leave a stray byte behind.
            CHECK(off == len);
            CHECK(tm.et_tm.tm_mon == 2);
            CHECK(tm.et_tm.tm_mday == 10);
            CHECK(tm.et_tm.tm_year == 126);
            CHECK(tm.et_tm.tm_hour == 11);
            CHECK(tm.et_tm.tm_min == 51);
            CHECK(tm.et_tm.tm_sec == 40);
        }
    }

    // Only the spaces above were added, so some other character in that spot
    // is still a mismatch.  U+200B sits next to U+2009 in the same block and
    // has "SPACE" in its name, but it has no width and is not a separator.
    {
        const char* fmt = "%b %e, %Y at %l:%M:%S %p";
        const char* bad_timestamps[] = {
            "Mar 10, 2026 at 11:51:40_AM",
            "Mar 10, 2026 at 11:51:40\xe2\x80\x8b"
            "AM",  // U+200B ZERO WIDTH SPACE
            "Mar 10, 2026 at 11:51:40\xe2\x80\x90"
            "AM",  // U+2010 HYPHEN
        };

        for (const auto* ts : bad_timestamps) {
            exttm tm;
            off_t off = 0;

            bool rc = ptime_fmt(fmt, &tm, ts, off, strlen(ts));
            CHECK(!rc);
        }
    }

    // The same timestamp, however it spells the space before the marker,
    // scans with the built-in formats and lands on the same time.  The last
    // one also leaves the day and hour unpadded, which is how Apple writes
    // them.
    {
        struct {
            const char* sc_timestamp;
            int sc_mday;
            int sc_hour;
        } cases[] = {
            {"Mar 10, 2026 at 11:51:40 AM", 10, 11},
            {"Mar 10, 2026 at 11:51:40\xc2\xa0"
             "AM",
             10,
             11},
            {"Mar 10, 2026 at 11:51:40\xe2\x80\xaf"
             "AM",
             10,
             11},
            {"Mar 5, 2026 at 9:51:40\xe2\x80\xaf"
             "PM",
             5,
             21},
        };
        time_t ascii_secs = 0;

        for (const auto& sc : cases) {
            date_time_scanner dts;
            timeval tv;
            exttm tm;

            printf("scanning %s\n", sc.sc_timestamp);
            const auto* rc = dts.scan(
                sc.sc_timestamp, strlen(sc.sc_timestamp), nullptr, &tm, tv);
            CHECK(rc != nullptr);
            CHECK(tm.et_tm.tm_mon == 2);
            CHECK(tm.et_tm.tm_year == 126);
            CHECK(tm.et_tm.tm_mday == sc.sc_mday);
            CHECK(tm.et_tm.tm_hour == sc.sc_hour);
            CHECK(tm.et_tm.tm_min == 51);
            CHECK(tm.et_tm.tm_sec == 40);

            // the three spellings of the same instant agree
            if (sc.sc_mday == 10) {
                if (ascii_secs == 0) {
                    ascii_secs = tv.tv_sec;
                } else {
                    CHECK(tv.tv_sec == ascii_secs);
                }
            }
        }
    }
}

TEST_CASE("date_time_scanner same minute with a different offset")
{
    static const char* const TS1 = "2022-03-02T10:20:30-0700";
    static const char* const TS2 = "2022-03-02T10:20:31+0000";

    date_time_scanner dts;
    timeval tv1, tv2;
    exttm tm1, tm2;

    REQUIRE(dts.scan(TS1, strlen(TS1), nullptr, &tm1, tv1, false) != nullptr);
    REQUIRE(dts.scan(TS2, strlen(TS2), nullptr, &tm2, tv2, false) != nullptr);

    // Same wall-clock minute, but seven hours apart.
    CHECK(tv2.tv_sec - tv1.tv_sec == 1 - 7 * 60 * 60);
}

TEST_CASE("date_time_scanner rejects non-digit fields")
{
    const char* const formats[] = {"%Y-%m-%d %H:%M:%S", nullptr};
    date_time_scanner dts;
    timeval tv;
    exttm tm;

    for (const auto* timestamp : {"2022-03-02 10:0::30",
                                  "2022-03-02 10:/::30",
                                  "2022-03-02  ::15:30",
                                  "2022-03- : 10:15:30",
                                  "202:-03-02 10:15:30"}) {
        CAPTURE(timestamp);
        CHECK(dts.scan(timestamp, strlen(timestamp), formats, &tm, tv, false)
              == nullptr);
    }

    for (const auto* timestamp : {"2022-03-02 08:15:30",
                                  "2022-03- 2  8:15:30"}) {
        CAPTURE(timestamp);
        REQUIRE(dts.scan(timestamp, strlen(timestamp), formats, &tm, tv, false)
                == timestamp + strlen(timestamp));
        CHECK(tm.et_tm.tm_year == 122);
        CHECK(tm.et_tm.tm_mday == 2);
        CHECK(tm.et_tm.tm_hour == 8);
        CHECK(tm.et_tm.tm_min == 15);
        CHECK(tm.et_tm.tm_sec == 30);
    }
}

TEST_CASE("date_time_scanner does not read single-digit seconds as two digits")
{
    static const char* const TS = "2022-03-02 10:15:3 request done";
    date_time_scanner dts;
    timeval tv;
    exttm tm;

    const auto* end = dts.scan(TS, strlen(TS), nullptr, &tm, tv, false);
    REQUIRE(end != nullptr);
    CHECK(end == TS + strlen("2022-03-02 10:15"));
    CHECK(tm.et_tm.tm_sec == 0);
}

TEST_CASE("date_time_scanner scan_relocking")
{
    static const char* const TS1 = "2022-03-02T10:00";
    static const char* const TS2 = "2022-03-02 10:00:00.123";

    timeval tv;
    exttm tm;

    SUBCASE("scan() stays on the locked format")
    {
        date_time_scanner dts;

        REQUIRE(dts.scan(TS1, strlen(TS1), nullptr, &tm, tv, false) != nullptr);
        CHECK(dts.scan(TS2, strlen(TS2), nullptr, &tm, tv, false) == nullptr);
    }

    SUBCASE("scan_relocking() finds the new format")
    {
        date_time_scanner dts;

        REQUIRE(dts.scan_relocking(TS1, strlen(TS1), nullptr, &tm, tv, false)
                != nullptr);
        CHECK(dts.scan_relocking(TS2, strlen(TS2), nullptr, &tm, tv, false)
              == TS2 + strlen(TS2));
        CHECK(tm.et_tm.tm_hour == 10);
        CHECK(tm.et_tm.tm_min == 0);
        CHECK(tv.tv_usec == 123000);
    }

    SUBCASE("scan_relocking() keeps the lock when nothing else matches")
    {
        static const char* const BAD = "not a timestamp";

        date_time_scanner dts;

        REQUIRE(dts.scan_relocking(TS1, strlen(TS1), nullptr, &tm, tv, false)
                != nullptr);
        const auto locked_fmt = dts.dts_fmt_lock;
        REQUIRE(locked_fmt != -1);

        CHECK(dts.scan_relocking(BAD, strlen(BAD), nullptr, &tm, tv, false)
              == nullptr);
        CHECK(dts.dts_fmt_lock == locked_fmt);
    }

    SUBCASE("scan_relocking() returns a partial match")
    {
        static const char* const PARTIAL = "2022-03-02T11:30 and more";

        date_time_scanner dts;

        REQUIRE(dts.scan_relocking(TS1, strlen(TS1), nullptr, &tm, tv, false)
                != nullptr);
        const auto locked_fmt = dts.dts_fmt_lock;

        const auto* end = dts.scan_relocking(
            PARTIAL, strlen(PARTIAL), nullptr, &tm, tv, false);
        REQUIRE(end != nullptr);
        CHECK(end == PARTIAL + strlen("2022-03-02T11:30"));
        CHECK(tm.et_tm.tm_hour == 11);
        CHECK(tm.et_tm.tm_min == 30);
        CHECK(dts.dts_fmt_lock == locked_fmt);
    }
}
