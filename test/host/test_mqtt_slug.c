// SPDX-License-Identifier: GPL-3.0-or-later

#include "check.h"
#include "chb_identity.h"

static const char *slug(const char *id, const char *name)
{
    static char out[31];
    chb_slug(id, name, out, sizeof(out));
    return out;
}

static void test_names(void)
{
    CHECK_STR(slug("0000000000AbCdEf", "Living Room"), "living_room");
    CHECK_STR(slug("0000000000AbCdEf", "  Kids' Room 2 "), "kids_room_2");
    CHECK_STR(slug("0000000000AbCdEf", "S7 MaxV"), "s7_maxv");
    // Cut off, never ending in "_".
    CHECK_STR(slug("0000000000AbCdEf", "The robot of the upper floor"), "the_robot_of_the_upper_f");
}

static void test_ids(void)
{
    // Too little ASCII, as with most names in Chinese or Japanese.
    CHECK_STR(slug("0000000000AbCdEf", "\xe5\xae\xa2\xe5\xbb\xb3"), "robot_abcdef");
    CHECK_STR(slug("0000000000AbCdEf", "S7 \xe5\xae\xa2\xe5\xbb\xb3"), "robot_abcdef");
    CHECK_STR(slug("0000000000AbCdEf", ""), "robot_abcdef");
    CHECK_STR(slug("0000000000AbCdEf", NULL), "robot_abcdef");
    // Nothing that would split a topic level or match as a wildcard.
    CHECK_STR(slug("00000000/+#", ""), "robot_000___");
    CHECK_STR(slug("ab1", ""), "robot_ab1");
}

int main(void)
{
    test_names();
    test_ids();
    return check_done();
}
