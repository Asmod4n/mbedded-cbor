# Changelog

All notable changes to this project are documented in this file. The format is
based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this
project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.9.0] - unreleased

First public release.

### Added

- Decoding of CBOR (RFC 8949) into a tree (`cbor::decode`), lazy access without
  a tree (`cbor::lazy`), and JSONPath queries over CBOR (`cbor::at_path`,
  RFC 9535).
- Encoding of trees, values and described structs (`cbor::encode`,
  `cbor::structs`, `cbor::schema`), with C++26 reflection or Boost.PFR.
- Pointer members in structs (`T*`, `std::unique_ptr`, `std::shared_ptr`);
  cycles through `cbor::encode_cycles` and `cbor::decode_cycles` (tags 28
  and 29).
- Diagnostic notation in both directions (`cbor::diagnostic_notation`,
  `cbor::diag2cbor`, `cbor::parse_edn`).
- Errors as values (`cbor::result`, a `std::expected`), with limits on string
  length and container size, and a nesting depth checked against the stack of
  the thread.
- `include/cbor/version.hpp` with `CBOR_VERSION_MAJOR`, `CBOR_VERSION_MINOR`
  and `CBOR_VERSION_PATCH`.
