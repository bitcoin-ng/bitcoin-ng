# 0028 — Enable the remaining descriptor tests

Status: backlog
GIP: [GIP-0001 Network Identity](../gip/GIP-0001-network-identity/README.md)
Related: [descriptor tests](../gip/GIP-0001-network-identity/test/descriptor_tests.md), `src/test/descriptor_tests.cpp`

`descriptor_test_2` (multisig), `descriptor_test_3` (Miniscript) and
`descriptor_test_4` (inference and MuSig2) are disabled behind `#if 0`. Their
expected values were written for Bitcoin's key encodings; expect
`DescriptorID` changes from the WIF re-encoding.

## Steps

For each test in turn:

1. Change its `#if 0` guard to `#if 1`.
2. Rebuild and run `ctest -R '^descriptor_tests$' --output-on-failure`.
3. For a `DescriptorID` mismatch, record BNG's expected `uint256{...}`. For a
   checksum mismatch, update the expected checksum where the test checks it,
   and use the helper that keeps the checksum where it is incidental.

## Done when

All three run and pass.
