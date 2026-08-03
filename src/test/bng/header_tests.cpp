// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <primitives/block.h>
#include <streams.h>
#include <test/util/setup_common.h>
#include <uint256.h>

#include <boost/test/unit_test.hpp>

#include <cstdint>
#include <limits>

namespace {

CBlockHeader Header()
{
    CBlockHeader header;
    header.nVersion = 4;
    header.hashPrevBlock = uint256::ONE;
    header.hashMerkleRoot = uint256{2};
    header.hashHistoryMMRRoot = uint256{3};
    header.nTime = 1'700'000'000;
    header.nBits = 0x207fffff;
    header.nMajorWorkCtxSize = BNG_MAJOR_WORK_CTX_SIZE_DEFAULT;
    header.nMinorWorkRounds = BNG_MINOR_WORK_ROUNDS_FIXED;
    header.nHeight = 0x0a0b0c0d;
    header.nNonce = 0x11223344;
    return header;
}

DataStream SerializeHeader(const CBlockHeader& header)
{
    DataStream stream;
    stream << header;
    return stream;
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(bng_header_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(serialized_layout)
{
    const CBlockHeader header = Header();
    const DataStream stream = SerializeHeader(header);

    BOOST_CHECK_EQUAL(stream.size(), BNG_HEADER_V2_SIZE);
    BOOST_CHECK_EQUAL(::GetSerializeSize(header), BNG_HEADER_V2_SIZE);
    BOOST_CHECK_EQUAL(BNG_HEADER_V2_SIZE, 119U);
    BOOST_CHECK_EQUAL(BNG_HEADER_V2_NONCE_OFFSET, 115U);

    BOOST_CHECK_EQUAL(static_cast<unsigned>(static_cast<unsigned char>(stream[108])), BNG_MAJOR_WORK_CTX_SIZE_DEFAULT);
    BOOST_CHECK_EQUAL(static_cast<unsigned>(static_cast<unsigned char>(stream[109])), 0U);
    BOOST_CHECK_EQUAL(static_cast<unsigned>(static_cast<unsigned char>(stream[110])), BNG_MINOR_WORK_ROUNDS_FIXED);

    // nHeight occupies [111, 115), little-endian, keeping nNonce trailing.
    BOOST_CHECK_EQUAL(static_cast<unsigned>(static_cast<unsigned char>(stream[111])), 0x0dU);
    BOOST_CHECK_EQUAL(static_cast<unsigned>(static_cast<unsigned char>(stream[112])), 0x0cU);
    BOOST_CHECK_EQUAL(static_cast<unsigned>(static_cast<unsigned char>(stream[113])), 0x0bU);
    BOOST_CHECK_EQUAL(static_cast<unsigned>(static_cast<unsigned char>(stream[114])), 0x0aU);

    BOOST_CHECK_EQUAL(static_cast<unsigned>(static_cast<unsigned char>(stream[BNG_HEADER_V2_NONCE_OFFSET])), 0x44U);
    BOOST_CHECK_EQUAL(static_cast<unsigned>(static_cast<unsigned char>(stream[BNG_HEADER_V2_NONCE_OFFSET + 1])), 0x33U);
    BOOST_CHECK_EQUAL(static_cast<unsigned>(static_cast<unsigned char>(stream[BNG_HEADER_V2_NONCE_OFFSET + 2])), 0x22U);
    BOOST_CHECK_EQUAL(static_cast<unsigned>(static_cast<unsigned char>(stream[BNG_HEADER_V2_NONCE_OFFSET + 3])), 0x11U);
}

BOOST_AUTO_TEST_CASE(round_trip)
{
    const CBlockHeader header = Header();
    DataStream stream = SerializeHeader(header);

    CBlockHeader decoded;
    stream >> decoded;
    BOOST_CHECK_EQUAL(stream.size(), 0U);

    BOOST_CHECK_EQUAL(decoded.nVersion, header.nVersion);
    BOOST_CHECK(decoded.hashPrevBlock == header.hashPrevBlock);
    BOOST_CHECK(decoded.hashMerkleRoot == header.hashMerkleRoot);
    BOOST_CHECK(decoded.hashHistoryMMRRoot == header.hashHistoryMMRRoot);
    BOOST_CHECK_EQUAL(decoded.nTime, header.nTime);
    BOOST_CHECK_EQUAL(decoded.nBits, header.nBits);
    BOOST_CHECK_EQUAL(decoded.nMajorWorkCtxSize, header.nMajorWorkCtxSize);
    BOOST_CHECK_EQUAL(decoded.nMinorWorkRounds, header.nMinorWorkRounds);
    BOOST_CHECK_EQUAL(decoded.nHeight, header.nHeight);
    BOOST_CHECK_EQUAL(decoded.nNonce, header.nNonce);
    BOOST_CHECK(GetHeaderPreimageId(decoded) == GetHeaderPreimageId(header));

    // The full uint32_t range round-trips: a peer can claim any height, and the
    // wire format has no encoding, epoch or wrap handling to get wrong.
    CBlockHeader extreme = header;
    extreme.nHeight = std::numeric_limits<uint32_t>::max();
    DataStream extreme_stream = SerializeHeader(extreme);
    CBlockHeader extreme_decoded;
    extreme_stream >> extreme_decoded;
    BOOST_CHECK_EQUAL(extreme_decoded.nHeight, std::numeric_limits<uint32_t>::max());
}

BOOST_AUTO_TEST_CASE(null_header_has_zero_height)
{
    CBlockHeader header = Header();
    header.SetNull();
    BOOST_CHECK_EQUAL(header.nHeight, 0U);
}

BOOST_AUTO_TEST_CASE(hash_uses_extended_fields)
{
    const CBlockHeader base = Header();

    CBlockHeader changed_history = base;
    changed_history.hashHistoryMMRRoot = uint256{4};
    BOOST_CHECK(GetHeaderPreimageId(base) != GetHeaderPreimageId(changed_history));

    CBlockHeader changed_major = base;
    changed_major.nMajorWorkCtxSize += 1;
    BOOST_CHECK(GetHeaderPreimageId(base) != GetHeaderPreimageId(changed_major));

    CBlockHeader changed_minor = base;
    changed_minor.nMinorWorkRounds += 1;
    BOOST_CHECK(GetHeaderPreimageId(base) != GetHeaderPreimageId(changed_minor));

    // nHeight is inside the hashed payload, so a valid block cannot be
    // relabelled to a different height without redoing the work.
    CBlockHeader changed_height = base;
    changed_height.nHeight += 1;
    BOOST_CHECK(GetHeaderPreimageId(base) != GetHeaderPreimageId(changed_height));
}

BOOST_AUTO_TEST_SUITE_END()
