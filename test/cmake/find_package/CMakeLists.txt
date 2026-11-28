cmake_minimum_required(VERSION 3.25)
project(consumer LANGUAGES CXX)

find_package(mbedded-cbor ${CBOR_VERSION} CONFIG REQUIRED)

# The hardening of the C++ library is a choice of the user of mbedded-cbor, so the target gives no compile definition.
get_target_property(definitions mbedded-cbor::mbedded-cbor INTERFACE_COMPILE_DEFINITIONS)
if(definitions)
	message(FATAL_ERROR "mbedded-cbor::mbedded-cbor gives the compile definitions ${definitions} to its user")
endif()
add_executable(consumer ../consumer.cpp)
target_link_libraries(consumer PRIVATE mbedded-cbor::mbedded-cbor)
separate_arguments(warning_flags UNIX_COMMAND "${CBOR_WARNING_FLAGS}")
target_compile_options(consumer PRIVATE ${warning_flags})
