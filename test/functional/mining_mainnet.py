#!/usr/bin/env python3
# Copyright (c) 2025 The Bitcoin Core developers
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test the mining RPCs' difficulty reports across mainnet's two retargets.

Regtest does not retarget, so this replays a 2016-block mainnet chain stored
in data/mainnet_alt.json as (time offset from genesis, nonce) pairs. See
data/README.md for how it is mined.

  * Blocks 1..1007 fall in week 0, with block 1007 five seconds short of a
    week after genesis. Boundary 1008 is an energy boundary and raises
    ``nBits`` by the smallest step the compact form shows, 0x1f00ffff ->
    0x1f00fffe.
  * Block 1008 opens week 1, and 1009..2015 follow 300 s apart, so the period
    lasts under half a week. Boundary 2016 is a memory boundary: ``nBits``
    stays, ``nMajorWorkCtxSize`` goes 27 -> 28 and block 2016 seals a
    2^28-bit state.

``getmininginfo`` reports the next block's ``bits`` and
``major_work_ctx_size`` before each boundary, and ``getblock`` still reports
block 1's target at the end.

``--generate`` mines the chain instead of replaying it, on ``--miners`` CTAM
servers of its own that split each block's nonce range, and writes the data
file.

Without ``--generate`` the test skips: the data file holds no BNG chain until
one is mined on the final mainnet genesis (GIP-0006, after GIP-0011 and
GIP-0012).
"""

from concurrent.futures import ThreadPoolExecutor
from decimal import Decimal
import json
import os
import socket
import threading

from test_framework.blocktools import (
    create_coinbase,
    nbits_str,
    target_str,
)
from test_framework.messages import CBlock
from test_framework.test_framework import BitcoinTestFramework, SkipTest
from test_framework.util import assert_equal

from ctam_server_bootstrap import (  # noqa: E402 (path set by test_framework)
    CtamRefused,
    ctam_connect,
    ctam_mine,
    start_ctam_server,
)

# See data/README.md
COINBASE_SCRIPT_PUBKEY = "76a914eadbac7f36c37e39361168b7aaee3cb24a25312d88ac"

WEEK = 7 * 24 * 60 * 60     # consensus.dual_pow_week_seconds; the epoch is genesis's time
INTERVAL = 1008             # nPowTargetTimespan / nPowTargetSpacing
N_BLOCKS = 2 * INTERVAL
CTX_FLOOR = 27              # BNG_MAJOR_WORK_CTX_SIZE_DEFAULT

POW_LIMIT_BITS = 0x1f00ffff
POW_LIMIT_TARGET = 0xffff << 224
# Week 0 lasts 604795 s of the 604800 targeted: 0xffff * 604795 / 604800 is
# 0xfffe.75..., which the compact form truncates to 0xfffe.
RAISED_BITS = 0x1f00fffe
RAISED_TARGET = 0xfffe << 224


def time_offset(height):
    """Seconds from genesis to block ``height``'s timestamp."""
    if height < INTERVAL - 1:
        return height * 600
    if height == INTERVAL - 1:
        return WEEK - 5
    return WEEK + 600 + (height - INTERVAL) * 300


def scheduled_bits(height):
    return POW_LIMIT_BITS if height < INTERVAL else RAISED_BITS


def scheduled_ctx(height):
    return CTX_FLOOR if height < N_BLOCKS else CTX_FLOOR + 1


def difficulty(nbits):
    """GetDifficulty() in src/rpc/blockchain.cpp."""
    shift = nbits >> 24
    diff = 0xffff / (nbits & 0x00ffffff)
    while shift < 29:
        diff *= 256.0
        shift += 1
    while shift > 29:
        diff /= 256.0
        shift -= 1
    return diff


def assert_difficulty(reported, nbits):
    assert_equal(round(reported, 15), round(Decimal(difficulty(nbits)), 15))


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


class ParallelMiner:
    """Mainnet CTAM servers that search one header's nonce range together.

    A server runs one ``POST /mine`` at a time on one core, so each server
    takes every ``len(servers)``-th chunk of the range. Every solved block is
    connected to all of them, so each holds the parent of the next header.
    """

    CHUNK = 1 << 12  # a few seconds of hashing, well inside the HTTP timeout

    def __init__(self, count):
        self.servers = []
        self.pool = ThreadPoolExecutor(max_workers=count)
        try:
            for _ in range(count):
                self.servers.append(start_ctam_server(port=free_port(), chain="main", data_dir=False))
        except Exception:
            self.stop()
            raise

    def stop(self):
        self.pool.shutdown()
        for server in self.servers:
            server.stop()

    def _search(self, index, header_hex, found, stop):
        chunk = index
        while not stop.is_set():
            start = chunk * self.CHUNK
            if start > 0xFFFFFFFF:
                return
            answer = ctam_mine(self.servers[index].url, header_hex, start,
                               min(start + self.CHUNK - 1, 0xFFFFFFFF))
            if answer["found"]:
                found.append(answer)
                stop.set()
            chunk += len(self.servers)

    def solve(self, block):
        """Set ``block.nNonce`` to one whose digest meets ``block.nBits``, and connect the block."""
        block.nNonce = 0
        header_hex = block._serialize_header().hex()
        found, stop = [], threading.Event()
        searches = [self.pool.submit(self._search, i, header_hex, found, stop)
                    for i in range(len(self.servers))]
        for search in searches:
            search.result()
        assert found, f"no nonce meets nBits at height {block.nHeight}"
        block.nNonce = found[0]["nonce"]
        assert_equal(block._serialize_header().hex(), found[0]["header_hex"])
        for server in self.servers:
            try:
                ctam_connect(server.url, found[0]["header_hex"])
            except CtamRefused as refusal:
                if refusal.code != "already-connected":
                    raise


class MiningMainnetTest(BitcoinTestFramework):

    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.chain = "" # main
        self.rpc_timeout = 600

    def add_options(self, parser):
        parser.add_argument(
            '--datafile',
            default='data/mainnet_alt.json',
            help='Block data file (default: %(default)s)',
        )
        parser.add_argument(
            '--generate',
            action='store_true',
            help='Mine the chain and write it to the data file',
        )
        parser.add_argument(
            '--miners',
            type=int,
            default=8,
            help='CTAM servers mining in parallel with --generate (default: %(default)s)',
        )

    def skip_test_if_missing_module(self):
        if not self.options.generate:
            raise SkipTest("no BNG mainnet chain is mined yet: GIP-0006, after GIP-0011 and GIP-0012")

    def mine(self, height, prev_hash, genesis_time, offset, nonce):
        """Submit block ``height``; solve it first when ``nonce`` is None. Return its id and nonce."""
        node = self.nodes[0]
        block = CBlock()
        block.nVersion = 0x20000000
        block.hashPrevBlock = int(prev_hash, 16)
        block.nTime = genesis_time + offset
        block.nBits = scheduled_bits(height)
        block.nMajorWorkCtxSize = scheduled_ctx(height)
        block.nHeight = height
        block.vtx = [create_coinbase(height=height, script_pubkey=bytes.fromhex(COINBASE_SCRIPT_PUBKEY),
                                     halving_period=210000)]
        block.hashMerkleRoot = block.calc_merkle_root()
        if nonce is None:
            self.miner.solve(block)
        else:
            block.nNonce = nonce
        assert_equal(node.submitblock(block.serialize().hex()), None)
        tip = node.getbestblockhash()
        assert_equal(node.getblockheader(tip, False), block._serialize_header().hex())
        return tip, block.nNonce

    def mine_to(self, height, chain, genesis_time):
        node = self.nodes[0]
        prev_hash = node.getbestblockhash()
        for h in range(node.getblockcount() + 1, height + 1):
            nonce = None if self.options.generate else chain['nonces'][h - 1]
            prev_hash, nonce = self.mine(h, prev_hash, genesis_time, chain['time_offsets'][h - 1], nonce)
            if self.options.generate:
                chain['nonces'].append(nonce)
        assert_equal(node.getblockcount(), height)

    def assert_next(self, height, nbits, target, ctx):
        info = self.nodes[0].getmininginfo()['next']
        assert_equal(info['height'], height)
        assert_equal(info['bits'], nbits_str(nbits))
        assert_equal(info['target'], target_str(target))
        assert_difficulty(info['difficulty'], nbits)
        assert_equal(info['major_work_ctx_size'], ctx)

    def assert_tip(self, nbits, target):
        info = self.nodes[0].getmininginfo()
        assert_equal(info['bits'], nbits_str(nbits))
        assert_equal(info['target'], target_str(target))
        assert_difficulty(info['difficulty'], nbits)

    def run_test(self):
        self.miner = None
        try:
            self.run_scenario()
        finally:
            if self.miner is not None:
                self.miner.stop()

    def run_scenario(self):
        node = self.nodes[0]
        # Clear disk space warning
        node.stderr.seek(0)
        node.stderr.truncate()
        genesis_time = node.getblockheader(node.getblockhash(0))['time']
        path = os.path.join(os.path.dirname(os.path.realpath(__file__)), self.options.datafile)

        if self.options.generate:
            self.log.info(f"Mine the chain on {self.options.miners} CTAM servers")
            self.miner = ParallelMiner(self.options.miners)
            chain = {'time_offsets': [time_offset(h) for h in range(1, N_BLOCKS + 1)], 'nonces': []}
        else:
            self.log.info("Load the stored mainnet chain")
            with open(path, encoding='utf-8') as f:
                chain = json.load(f)
            assert_equal(len(chain['time_offsets']), N_BLOCKS)
            assert_equal(len(chain['nonces']), N_BLOCKS)

        self.log.info("Week 0: boundary 1008 raises nBits by its smallest step, ctx stays %d", CTX_FLOOR)
        self.mine_to(INTERVAL - 1, chain, genesis_time)
        self.assert_tip(POW_LIMIT_BITS, POW_LIMIT_TARGET)
        self.assert_next(INTERVAL, RAISED_BITS, RAISED_TARGET, CTX_FLOOR)

        self.mine_to(INTERVAL, chain, genesis_time)
        self.assert_tip(RAISED_BITS, RAISED_TARGET)

        self.log.info("Week 1: boundary 2016 keeps nBits and raises ctx to %d", CTX_FLOOR + 1)
        self.mine_to(N_BLOCKS - 1, chain, genesis_time)
        self.assert_tip(RAISED_BITS, RAISED_TARGET)
        self.assert_next(N_BLOCKS, RAISED_BITS, RAISED_TARGET, CTX_FLOOR + 1)

        self.mine_to(N_BLOCKS, chain, genesis_time)
        tip = node.getblockheader(node.getbestblockhash())
        assert_equal((tip['height'], tip['bits'], tip['major_work_ctx_size']),
                     (N_BLOCKS, nbits_str(RAISED_BITS), CTX_FLOOR + 1))
        self.assert_next(N_BLOCKS + 1, RAISED_BITS, RAISED_TARGET, CTX_FLOOR + 1)

        self.log.info("getblock RPC should show historical target")
        block_info = node.getblock(node.getblockhash(1))
        assert_equal(block_info['bits'], nbits_str(POW_LIMIT_BITS))
        assert_equal(block_info['target'], target_str(POW_LIMIT_TARGET))
        assert_difficulty(block_info['difficulty'], POW_LIMIT_BITS)

        if self.options.generate:
            with open(path, 'w', encoding='utf-8') as f:
                json.dump(chain, f, indent=1)
                f.write('\n')
            self.log.info(f"Wrote {path}")


if __name__ == '__main__':
    MiningMainnetTest(__file__).main()
