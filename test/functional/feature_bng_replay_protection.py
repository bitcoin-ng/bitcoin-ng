#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test GIP-0002 replay protection: Bitcoin Core signatures must not verify here.

`src/test/bng/replay_protection_tests.cpp` proves the positive direction -- that
signatures committing to BNG_REPLAY_PROTECTION_FORKID do verify. That is the
easy half. Replay protection actually rests on the negative direction: a
signature produced with Bitcoin Core's sighash preimage, which does not commit
to the fork id, must be *rejected*. Nothing asserted that, which is how a whole
suite of Core-signed test fixtures went unnoticed.

Two independent kinds of evidence here:

1. Transactions signed in this test with Core's preimage, via the framework's
   `sign_input_legacy_old` / `sign_input_segwitv0_old`. Each is submitted to the
   mempool twice -- once Core-signed (must be rejected) and once BNG-signed
   (must be accepted) -- so the test cannot pass by rejecting everything.

2. Genuine Bitcoin Core artifacts: the fully-signed BIP-174 PSBTs that
   `data/rpc_psbt.json` carried until they were regenerated for BNG. These were
   not produced here, so they are real outside evidence rather than a
   reconstruction of what Core's sighash is assumed to be.
"""

from decimal import Decimal

from test_framework.blocktools import COINBASE_MATURITY
from test_framework.messages import (
    COIN,
    COutPoint,
    CTransaction,
    CTxIn,
    CTxInWitness,
    CTxOut,
)
from test_framework.script import (
    CScript,
    sign_input_legacy,
    sign_input_legacy_old,
    sign_input_segwitv0,
    sign_input_segwitv0_old,
)
from test_framework.script_util import (
    key_to_p2pkh_script,
    key_to_p2wpkh_script,
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal
from test_framework.wallet_util import generate_keypair

FEE = Decimal("0.0001")

# Fully signed under Bitcoin Core's sighash. Lifted verbatim from the BIP-174
# vectors that data/rpc_psbt.json carried before they were regenerated for BNG.
CORE_SIGNED_PSBT = "cHNidP8BAJoCAAAAAljoeiG1ba8MI76OcHBFbDNvfLqlyHV5JPVFiHuyq911AAAAAAD/////g40EJ9DsZQpoqka7CwmK6kQiwHGyyng1Kgd5WdB86h0BAAAAAP////8CcKrwCAAAAAAWABTYXCtx0AYLCcmIauuBXlCZHdoSTQDh9QUAAAAAFgAUAK6pouXw+HaliN9VRuh0LR2HAI8AAAAAAAEAuwIAAAABqtc5MQGL0l+ErkALaISL4J23BurCrBgpi6vucatlb4sAAAAASEcwRAIgWPb8fGoz4bMVSNSByCbAFb0wE1qtQs1neQ2rZtKtJDsCIEoc7SYExnNbY5PltBaR3XiwDwxZQvufdRhW+qk4FX26Af7///8CgPD6AgAAAAAXqRQPuUY0IWlrgsgzryQceMF9295JNIfQ8gonAQAAABepFCnKdPigj4GZlCgYXJe12FLkBj9hh2UAAAAiAgKVg785rgpgl0etGZrd1jT6YQhVnWxc05tMIYPxq5bgf0cwRAIgdAGK1BgAl7hzMjwAFXILNoTMgSOJEEjn282bVa1nnJkCIHPTabdA4+tT3O+jOCPIBwUUylWn3ZVE8VfBZ5EyYRGMASICAtq2H/SaFNtqfQKwzR+7ePxLGDErW05U2uTbovv+9TbXSDBFAiEA9hA4swjcHahlo0hSdG8BV3KTQgjG0kRUOTzZm98iF3cCIAVuZ1pnWm0KArhbFOXikHTYolqbV2C+ooFvZhkQoAbqAQEDBAEAAAABBEdSIQKVg785rgpgl0etGZrd1jT6YQhVnWxc05tMIYPxq5bgfyEC2rYf9JoU22p9ArDNH7t4/EsYMStbTlTa5Nui+/71NtdSriIGApWDvzmuCmCXR60Zmt3WNPphCFWdbFzTm0whg/GrluB/ENkMak8AAACAAAAAgAAAAIAiBgLath/0mhTban0CsM0fu3j8SxgxK1tOVNrk26L7/vU21xDZDGpPAAAAgAAAAIABAACAAAEBIADC6wsAAAAAF6kUt/X69A49QKWkWbHbNTXyty+pIeiHIgIDCJ3BDHrG21T5EymvYXMz2ziM6tDCMfcjN50bmQMLAtxHMEQCIGLrelVhB6fHP0WsSrWh3d9vcHX7EnWWmn84Pv/3hLyyAiAMBdu3Rw2/LwhVfdNWxzJcHtMJE+mWzThAlF2xIijaXwEiAgI63ZBPPW3PWd25BrDe4jUpt/+57VDl6GFRkmhgIh8Oc0cwRAIgZfRbpZmLWaJ//hp77QFq8fH5DVSzqo90UKpfVqJRA70CIH9yRwOtHtuWaAsoS1bU/8uI9/t1nqu+CKow8puFE4PSAQEDBAEAAAABBCIAIIwjUxc3Q7WV37Sge3K6jkLjeX2nTof+fZ10l+OyAokDAQVHUiEDCJ3BDHrG21T5EymvYXMz2ziM6tDCMfcjN50bmQMLAtwhAjrdkE89bc9Z3bkGsN7iNSm3/7ntUOXoYVGSaGAiHw5zUq4iBgI63ZBPPW3PWd25BrDe4jUpt/+57VDl6GFRkmhgIh8OcxDZDGpPAAAAgAAAAIADAACAIgYDCJ3BDHrG21T5EymvYXMz2ziM6tDCMfcjN50bmQMLAtwQ2QxqTwAAAIAAAACAAgAAgAAiAgOppMN/WZbTqiXbrGtXCvBlA5RJKUJGCzVHU+2e7KWHcRDZDGpPAAAAgAAAAIAEAACAACICAn9jmXV9Lv9VoTatAsaEsYOLZVbl8bazQoKpS2tQBRCWENkMak8AAACAAAAAgAUAAIAA"


class BngReplayProtectionTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def fund(self, script_pubkey):
        """Pay 1 BNG to script_pubkey and return its outpoint and amount."""
        node = self.nodes[0]
        address = node.decodescript(script_pubkey.hex())["address"]
        txid = node.sendtoaddress(address, 1)
        self.generate(node, 1)
        # The node has no -txindex, so go through the wallet's copy.
        funding = node.decoderawtransaction(node.gettransaction(txid)["hex"])
        vout = next(o["n"] for o in funding["vout"]
                    if o["scriptPubKey"]["hex"] == script_pubkey.hex())
        return COutPoint(int(txid, 16), vout), funding["vout"][vout]["value"]

    def spend_to_wallet(self, outpoint, amount):
        """An unsigned 1-in 1-out transaction paying back to the node's wallet."""
        tx = CTransaction()
        tx.version = 2
        tx.vin = [CTxIn(outpoint)]
        tx.vout = [CTxOut(int((amount - FEE) * COIN),
                          bytes.fromhex(self.nodes[0].getaddressinfo(
                              self.nodes[0].getnewaddress())["scriptPubKey"]))]
        return tx

    def check_rejected_then_accepted(self, kind, core_tx, bng_tx):
        """Core's signature must be rejected; BNG's on the same tx accepted."""
        node = self.nodes[0]

        core_result = node.testmempoolaccept([core_tx.serialize().hex()])[0]
        self.log.info("%s Core-signed: allowed=%s reject-reason=%s",
                      kind, core_result["allowed"], core_result.get("reject-reason"))
        assert_equal(core_result["allowed"], False)
        # Rejected by script verification, not by some incidental policy rule.
        # In practice CHECKSIG returns false and BIP-146 NULLFAIL reports it;
        # the flag prefix is mandatory- or mempool- depending on which set the
        # violated flag belongs to, so match on the common part.
        assert "script-verify-flag-failed" in core_result["reject-reason"], core_result

        bng_result = node.testmempoolaccept([bng_tx.serialize().hex()])[0]
        assert_equal(bng_result["allowed"], True)
        # And it is genuinely spendable, not merely well-formed.
        node.sendrawtransaction(bng_tx.serialize().hex())
        self.log.info("%s BNG-signed: accepted and relayed", kind)

    def test_legacy_p2pkh(self):
        self.log.info("Legacy P2PKH: Core's sighash must not satisfy the script")
        privkey, pubkey = generate_keypair()
        script_pubkey = key_to_p2pkh_script(pubkey)
        outpoint, amount = self.fund(script_pubkey)

        core_tx = self.spend_to_wallet(outpoint, amount)
        core_tx.vin[0].scriptSig = bytes(CScript([pubkey]))
        sign_input_legacy_old(core_tx, 0, script_pubkey, privkey)

        bng_tx = self.spend_to_wallet(outpoint, amount)
        bng_tx.vin[0].scriptSig = bytes(CScript([pubkey]))
        sign_input_legacy(bng_tx, 0, script_pubkey, privkey)

        # Same transaction, same key, same prevout -- only the preimage differs.
        assert core_tx.vin[0].scriptSig != bng_tx.vin[0].scriptSig
        self.check_rejected_then_accepted("P2PKH", core_tx, bng_tx)

    def test_segwit_v0_p2wpkh(self):
        self.log.info("SegWit v0 P2WPKH: Core's sighash must not satisfy the script")
        privkey, pubkey = generate_keypair()
        script_pubkey = key_to_p2wpkh_script(pubkey)
        outpoint, amount = self.fund(script_pubkey)
        # BIP-143 scriptCode for P2WPKH is the corresponding P2PKH script.
        script_code = key_to_p2pkh_script(pubkey)
        value = int(amount * COIN)

        core_tx = self.spend_to_wallet(outpoint, amount)
        core_tx.wit.vtxinwit = [CTxInWitness()]
        core_tx.wit.vtxinwit[0].scriptWitness.stack = [pubkey]
        sign_input_segwitv0_old(core_tx, 0, script_code, value, privkey)

        bng_tx = self.spend_to_wallet(outpoint, amount)
        bng_tx.wit.vtxinwit = [CTxInWitness()]
        bng_tx.wit.vtxinwit[0].scriptWitness.stack = [pubkey]
        sign_input_segwitv0(bng_tx, 0, script_code, value, privkey)

        assert (core_tx.wit.vtxinwit[0].scriptWitness.stack[0]
                != bng_tx.wit.vtxinwit[0].scriptWitness.stack[0])
        self.check_rejected_then_accepted("P2WPKH", core_tx, bng_tx)

    def test_core_signed_psbt(self):
        self.log.info("A real Core-signed BIP-174 PSBT must not finalize here")
        node = self.nodes[0]

        # It still decodes -- GIP-0002 changes the sighash, not the encoding.
        decoded = node.decodepsbt(CORE_SIGNED_PSBT)
        assert_equal(len(decoded["inputs"]), 2)
        assert all("partial_signatures" in i for i in decoded["inputs"])

        # But the signatures do not verify, so no scriptSig can be assembled.
        finalized = node.finalizepsbt(CORE_SIGNED_PSBT, False)
        assert_equal(finalized["complete"], False)
        assert "hex" not in node.finalizepsbt(CORE_SIGNED_PSBT, True)

        # And the analyzer agrees it is not ready to finalize.
        assert node.analyzepsbt(CORE_SIGNED_PSBT)["next"] != "finalizer"
        self.log.info("Core-signed PSBT decodes but cannot be finalized")

    def run_test(self):
        self.generate(self.nodes[0], COINBASE_MATURITY + 1)
        self.test_legacy_p2pkh()
        self.test_segwit_v0_p2wpkh()
        self.test_core_signed_psbt()


if __name__ == "__main__":
    BngReplayProtectionTest(__file__).main()
