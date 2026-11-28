// The tests cmake_standard_cxx20 and cmake_standard_cxx23 compile this file. rfc8949.hpp includes no standard header
// that C++20 lacks, so with -std=c++20 only the check of error.hpp stops the build, and with -std=c++23 it builds.
#include <cbor/rfc8949.hpp>

int main()
{
}
