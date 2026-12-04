# Various test vectors

## mainnet_alt.json

A 2016-block BNG mainnet chain for `mining_mainnet.py`, which describes its
schedule: an energy boundary at 1008 that raises `nBits` from `0x1f00ffff` to
`0x1f00fffe`, then a memory boundary at 2016 that raises `nMajorWorkCtxSize`
from 27 to 28.

Every block is fixed by its height except its timestamp and nonce. The file
holds those as `time_offsets`, seconds after the genesis block's time, and
`nonces`; the test rebuilds the blocks from them without redoing the proof of
work. The timestamps follow the schedule in `mining_mainnet.py`, so only the
nonce is ground.

Mine the chain again whenever a mainnet block can no longer be rebuilt from
the file: a new mainnet genesis, a header or coinbase change, or a change to
CTA-SHA256. The test does it itself: it starts `--miners` mainnet CTAM servers
that split each block's nonce range through `POST /mine`, submits every block
to its node, and overwrites the data file:

```sh
build_all_test/test/functional/mining_mainnet.py --generate --miners 8
```

A block at `0x1f00ffff` takes about 65 000 tries. Measured 2026-12-04, one
release `ctam` server hashed about 1450 headers a second on one core, which
puts the whole chain at about 25 CPU-hours.

The coinbase pays to a `pkh()` output derived from the first BIP32 test vector
master key:

```
pkh(xprv9s21ZrQH143K3QTDL4LXw2F7HEK3wJUD2nW2nRk4stbPy6cq3jPPqjiChkVvvNKmPGJxWUtg6LnF5kejMRNNU3TGtRBeJgk33yuGBxrMPHi/44h/0h/0h/<0;1>/*)#fkjtr0yn
```
