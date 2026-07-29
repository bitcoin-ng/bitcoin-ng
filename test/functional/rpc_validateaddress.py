#!/usr/bin/env python3
# Copyright (c) 2023 The Bitcoin Core developers
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test validateaddress for main chain

BNG's mainnet bech32 HRP is "bng", not "bc" (see
src/kernel/chainparams.cpp). The BIP-173/BIP-350 reference vectors are
published with the "bc" HRP, so on a BNG mainnet node every one of them is a
foreign HRP and collapses to the single generic error "Invalid or unsupported
Segwit (Bech32) or Base58 encoding." -- which exercises nothing of the bech32
decoder.

So the "bc" vectors below are re-encoded under the "bng" HRP: the witness
version and program are kept byte for byte, the checksum is recomputed with the
same variant (bech32 vs bech32m) the reference vector used, and each vector's
deliberate defect (corrupt checksum, mixed case, out-of-charset character,
oversized program, bad padding, ...) is reproduced exactly. Every re-encoded
vector was verified to produce the same validateaddress error string as the
reference vector it was derived from; only the `error_locations` offsets shift,
because "bng" is one character longer than "bc".

Vectors whose defect *is* the HRP ("tc1", "tb1") are kept verbatim -- they are
still foreign HRPs on BNG, so they test what they always tested.

Because the re-encoded vectors are no longer the published reference strings,
BITCOIN_MAINNET_DATA keeps the untouched BIP-173/350 vectors around for the one
assertion they can still make on BNG: a Bitcoin mainnet address is never valid
here.
"""

from test_framework.test_framework import BitcoinTestFramework

from test_framework.util import assert_equal

INVALID_DATA = [
    # BIP 173
    (
        "tc1qw508d6qejxtdg4y5r3zarvary0c5xw7kg3g4ty",
        "Invalid or unsupported Segwit (Bech32) or Base58 encoding.",  # Invalid hrp
        [],
    ),
    ("bng1qw508d6qejxtdg4y5r3zarvary0c5xw7ke53h7s", "Invalid Bech32 checksum", [42]),
    (
        "BNG13W508D6QEJXTDG4Y5R3ZARVARY0C5XW7KXXHGUS",
        "Version 1+ witness address must use Bech32m checksum",
        [],
    ),
    (
        "bng1rw5y6yefz",
        "Version 1+ witness address must use Bech32m checksum",  # Invalid program length
        [],
    ),
    (
        "bng10w508d6qejxtdg4y5r3zarvary0c5xw7kw508d6qejxtdg4y5r3zarvary0c5xw7kw5te8ezj",
        "Version 1+ witness address must use Bech32m checksum",  # Invalid program length
        [],
    ),
    (
        "BNG1QR508D6QEJXTDG4Y5R3ZARVARYV884X0Q",
        "Invalid Bech32 v0 address program size (16 bytes), per BIP141",
        [],
    ),
    (
        "tb1qrp33g0q5c5txsp9arysrx4k6zdkfs4nce4xj0gdcccefvpysxf3q0sL5k7",
        "Invalid or unsupported Segwit (Bech32) or Base58 encoding.",  # tb1, Mixed case
        [],
    ),
    (
        "BNG1QW508D6QEJXTDG4Y5R3ZARVARY0C5XW7KE53h70",
        "Invalid character or mixed case",  # bng1, Mixed case, not in BIP 173 test vectors
        [40],
    ),
    (
        "bng1zw508d6qejxtdg4y5r3zarvaryvqh6ucl3",
        "Version 1+ witness address must use Bech32m checksum",  # Wrong padding
        [],
    ),
    (
        "tb1qrp33g0q5c5txsp9arysrx4k6zdkfs4nce4xj0gdcccefvpysxf3pjxtptv",
        "Invalid or unsupported Segwit (Bech32) or Base58 encoding.",  # tb1, Non-zero padding in 8-to-5 conversion
        [],
    ),
    ("bng1ul8phq", "Empty Bech32 data section", []),
    # BIP 350
    (
        "tc1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vq5zuyut",
        "Invalid or unsupported Segwit (Bech32) or Base58 encoding.",  # Invalid human-readable part
        [],
    ),
    (
        "bng1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vqr9xehy",
        "Version 1+ witness address must use Bech32m checksum",  # Invalid checksum (Bech32 instead of Bech32m)
        [],
    ),
    (
        "tb1z0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vqglt7rf",
        "Invalid or unsupported Segwit (Bech32) or Base58 encoding.",  # tb1, Invalid checksum (Bech32 instead of Bech32m)
        [],
    ),
    (
        "BNG1S0XLXVLHEMJA6C4DQV22UAPCTQUPFHLXM9H8Z3K2E72Q4K9HCZ7VQQ6V7LK",
        "Version 1+ witness address must use Bech32m checksum",  # Invalid checksum (Bech32 instead of Bech32m)
        [],
    ),
    (
        "bng1qw508d6qejxtdg4y5r3zarvary0c5xw7kvgpmmd",
        "Version 0 witness address must use Bech32 checksum",  # Invalid checksum (Bech32m instead of Bech32)
        [],
    ),
    (
        "tb1q0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vq24jc47",
        "Invalid or unsupported Segwit (Bech32) or Base58 encoding.",  # tb1, Invalid checksum (Bech32m instead of Bech32)
        [],
    ),
    (
        "bng1p38j9r5y49hruaue7wxjce0updqjuyyx0kh56v8s25huc6995vvpql84oz8",
        "Invalid Base 32 character",  # Invalid character in checksum
        [60],
    ),
    (
        "BNG130XLXVLHEMJA6C4DQV22UAPCTQUPFHLXM9H8Z3K2E72Q4K9HCZ7VQ2DVH82",
        "Invalid Bech32 address witness version",
        [],
    ),
    ("bng1pw54zxjhe", "Invalid Bech32 address program size (1 byte)", []),
    (
        "bng1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7v8n0nx0muaewav25eyas63",
        "Invalid Bech32 address program size (41 bytes)",
        [],
    ),
    (
        "BNG1QR508D6QEJXTDG4Y5R3ZARVARYV884X0Q",
        "Invalid Bech32 v0 address program size (16 bytes), per BIP141",
        [],
    ),
    (
        "tb1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vq47Zagq",
        "Invalid or unsupported Segwit (Bech32) or Base58 encoding.",  # tb1, Mixed case
        [],
    ),
    (
        "bng1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7v07qq7zqdj",
        "Invalid padding in Bech32 data section",  # zero padding of more than 4 bits
        [],
    ),
    (
        "tb1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vpggkg4j",
        "Invalid or unsupported Segwit (Bech32) or Base58 encoding.",  # tb1, Non-zero padding in 8-to-5 conversion
        [],
    ),
    ("bng1ul8phq", "Empty Bech32 data section", []),
]
VALID_DATA = [
    # BIP 350
    (
        "BNG1QW508D6QEJXTDG4Y5R3ZARVARY0C5XW7KE53H70",
        "0014751e76e8199196d454941c45d1b3a323f1433bd6",
    ),
    # (
    #   "tb1qrp33g0q5c5txsp9arysrx4k6zdkfs4nce4xj0gdcccefvpysxf3q0sl5k7",
    #   "00201863143c14c5166804bd19203356da136c985678cd4d27a1b8c6329604903262",
    # ),
    (
        "bng1qrp33g0q5c5txsp9arysrx4k6zdkfs4nce4xj0gdcccefvpysxf3qvhtuvc",
        "00201863143c14c5166804bd19203356da136c985678cd4d27a1b8c6329604903262",
    ),
    (
        "bng1pw508d6qejxtdg4y5r3zarvary0c5xw7kw508d6qejxtdg4y5r3zarvary0c5xw7k4tls6k",
        "5128751e76e8199196d454941c45d1b3a323f1433bd6751e76e8199196d454941c45d1b3a323f1433bd6",
    ),
    ("BNG1SW50Q9KHP8Q", "6002751e"),
    ("bng1zw508d6qejxtdg4y5r3zarvaryvlxm4j3", "5210751e76e8199196d454941c45d1b3a323"),
    # (
    #   "tb1qqqqqp399et2xygdj5xreqhjjvcmzhxw4aywxecjdzew6hylgvsesrxh6hy",
    #   "0020000000c4a5cad46221b2a187905e5266362b99d5e91c6ce24d165dab93e86433",
    # ),
    (
        "bng1qqqqqp399et2xygdj5xreqhjjvcmzhxw4aywxecjdzew6hylgvsesqprjdz",
        "0020000000c4a5cad46221b2a187905e5266362b99d5e91c6ce24d165dab93e86433",
    ),
    # (
    #   "tb1pqqqqp399et2xygdj5xreqhjjvcmzhxw4aywxecjdzew6hylgvsesf3hn0c",
    #   "5120000000c4a5cad46221b2a187905e5266362b99d5e91c6ce24d165dab93e86433",
    # ),
    (
        "bng1pqqqqp399et2xygdj5xreqhjjvcmzhxw4aywxecjdzew6hylgvses2krm47",
        "5120000000c4a5cad46221b2a187905e5266362b99d5e91c6ce24d165dab93e86433",
    ),
    (
        "bng1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vqkek4jx",
        "512079be667ef9dcbbac55a06295ce870b07029bfcdb2dce28d959f2815b16f81798",
    ),
    # PayToAnchor(P2A)
    (
        "bng1pfeesacg9mm",
        "51024e73",
    ),
]
# The untouched BIP-173/350 vectors that VALID_DATA was re-encoded from. They
# are valid Bitcoin mainnet addresses and must never be accepted by BNG. The
# error string is not asserted: short vectors fall through to the Base58 decoder
# and get its error instead of the segwit one.
BITCOIN_MAINNET_DATA = [
    "BC1QW508D6QEJXTDG4Y5R3ZARVARY0C5XW7KV8F3T4",
    "bc1qrp33g0q5c5txsp9arysrx4k6zdkfs4nce4xj0gdcccefvpysxf3qccfmv3",
    "bc1pw508d6qejxtdg4y5r3zarvary0c5xw7kw508d6qejxtdg4y5r3zarvary0c5xw7kt5nd6y",
    "BC1SW50QGDZ25J",
    "bc1zw508d6qejxtdg4y5r3zarvaryvaxxpcs",
    "bc1qqqqqp399et2xygdj5xreqhjjvcmzhxw4aywxecjdzew6hylgvses5wp4dt",
    "bc1pqqqqp399et2xygdj5xreqhjjvcmzhxw4aywxecjdzew6hylgvses7epu4h",
    "bc1p0xlxvlhemja6c4dqv22uapctqupfhlxm9h8z3k2e72q4k9hcz7vqzk5jj0",
    "bc1pfeessrawgf",
]


class ValidateAddressMainTest(BitcoinTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.chain = ""  # main
        self.num_nodes = 1
        self.extra_args = [["-prune=899"]] * self.num_nodes

    def check_valid(self, addr, spk):
        info = self.nodes[0].validateaddress(addr)
        assert_equal(info["isvalid"], True)
        assert_equal(info["scriptPubKey"], spk)
        assert "error" not in info
        assert "error_locations" not in info

    def check_invalid(self, addr, error_str, error_locations):
        res = self.nodes[0].validateaddress(addr)
        assert_equal(res["isvalid"], False)
        assert_equal(res["error"], error_str)
        assert_equal(res["error_locations"], error_locations)

    def check_rejected(self, addr):
        res = self.nodes[0].validateaddress(addr)
        assert_equal(res["isvalid"], False)
        assert "error" in res

    def test_validateaddress(self):
        for (addr, error, locs) in INVALID_DATA:
            self.check_invalid(addr, error, locs)
        for (addr, spk) in VALID_DATA:
            self.check_valid(addr, spk)
        for addr in BITCOIN_MAINNET_DATA:
            self.check_rejected(addr)

    def run_test(self):
        self.test_validateaddress()


if __name__ == "__main__":
    ValidateAddressMainTest(__file__).main()
