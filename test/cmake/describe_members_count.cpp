// The tests describe_members_count_* compile this file. With CBOR_TEST_DESCRIPTION_FEWER the description of point
// names one of its two members, and the build stops at the one check of the count of a description, through
// cbor::structs with CBOR_TEST_READER_STRUCTS and through cbor::schema with CBOR_TEST_READER_SCHEMA. With
// CBOR_TEST_DESCRIPTION_FULL the same build compiles, so the count is the cause of the stop.
#include <cbor/schema.hpp>
#include <cbor/structs.hpp>

#include <string>

struct point {
    int x;
    int y;
};

#if defined(CBOR_TEST_DESCRIPTION_FEWER)
CBOR_DEFINE_TYPE_MEMBERS(point, cbor::tag{1703}, x);
#else
CBOR_DEFINE_TYPE_MEMBERS(point, cbor::tag{1703}, x, y);
#endif

int main()
{
#if defined(CBOR_TEST_READER_SCHEMA)
    return cbor::schema<point>::encode(point{1, 2}).has_value() ? 0 : 1;
#else
    return cbor::structs<point>::decode(std::string()).has_value() ? 0 : 1;
#endif
}
