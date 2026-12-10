#include "c2.h"
#include "dsp.h"
#include "runtime.h"

#include <ams/iface/vita/DataPacket.h>
#include <ams/iface/vita/ExtensionDataContextPacket.h>
#include <ams/iface/vita/FixedDataPacket.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <array>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace ams::iface::vita;
using rf_fm_demod::c2::parse_server_frame;

TEST(OwpServerFrameParserTest, ParsesOkErrInfoAndMsgFrames) {
  const auto ok = parse_server_frame("+OK");
  EXPECT_EQ(ok.op, "+OK");
  EXPECT_TRUE(ok.first.empty());
  EXPECT_TRUE(ok.second.empty());

  const auto err =
      parse_server_frame("-ERR Invalid-Message malformed payload body");
  EXPECT_EQ(err.op, "-ERR");
  EXPECT_EQ(err.first, "Invalid-Message");
  EXPECT_EQ(err.second, "malformed payload body");

  const auto info = parse_server_frame(
      R"json(INFO {"version":"1.0","server_id":"sleet-1","uuids":{"system":"550e8400-e29b-41d4-a716-446655440000","service":"550e8400-e29b-41d4-a716-446655440001"},"system_label":"Platform"})json");
  EXPECT_EQ(info.op, "INFO");
  EXPECT_FALSE(info.first.empty());

  const auto msg =
      parse_server_frame(R"json(MSG pos1 {"PositionReport":{}})json");
  EXPECT_EQ(msg.op, "MSG");
  EXPECT_EQ(msg.first, "pos1");
  EXPECT_EQ(msg.second, R"json({"PositionReport":{}})json");
}

TEST(OwpServerFrameParserTest, RejectsMalformedServerFrames) {
  EXPECT_THROW(static_cast<void>(parse_server_frame("")), std::runtime_error);
  EXPECT_THROW(static_cast<void>(parse_server_frame("+OK unexpected")),
               std::runtime_error);
  EXPECT_THROW(static_cast<void>(parse_server_frame("-ERR")),
               std::runtime_error);
  EXPECT_THROW(static_cast<void>(parse_server_frame("INFO")),
               std::runtime_error);
  EXPECT_THROW(static_cast<void>(parse_server_frame("INFO {}")),
               std::runtime_error);
  EXPECT_THROW(static_cast<void>(parse_server_frame("MSG bad/sid {}")),
               std::runtime_error);
  EXPECT_THROW(static_cast<void>(parse_server_frame("MSG pos1")),
               std::runtime_error);
  EXPECT_THROW(static_cast<void>(parse_server_frame("PING")),
               std::runtime_error);
}

TEST(Vita49DemodIntegrationTest,
     DeserializesVita49DataPacketIntoIqDemodPipeline) {
  const std::array<std::uint32_t, 4> payload_words{
      htonl(0x40000000U),
      htonl(0x00004000U),
      htonl(0xC0000000U),
      htonl(0x0000C000U),
  };

  FixedDataPacket<128> packet{};
  auto builder = packet.builder();
  builder.setStreamId(0x00010001U);
  builder.setTimestampInt(1'700'000'000U);
  builder.setTimestampFracHigh(0U);
  builder.setTimestampFracLow(500'000U);
  builder.setPacketCount(3U);
  builder.setInfoClassType(InfoClassCodeType::RxCommBaseSet);
  builder.setPayload(payload_words);

  DataTrailerBuilder trailer;
  trailer.setSampleFrameIndicatorEnables(0x03U);
  trailer.setSampleFrameIndicators(0x01U);
  builder.setTrailer(trailer);

  const std::size_t written = builder.finalize();
  ASSERT_EQ(written,
            DataPacketView::getPrologueWords() + payload_words.size() + 1U);

  const DataPacketView view = packet.view();
  ASSERT_TRUE(view.isValid());
  EXPECT_EQ(view.getStreamId(), 0x00010001U);
  EXPECT_EQ(view.getPacketCount(), 3U);

  std::vector<ams::iface::rfmel::MELComplex<std::int16_t>> samples;
  for (const std::uint32_t word : view.getPayload()) {
    const std::uint32_t host_word = ntohl(word);
    samples.emplace_back(
        static_cast<std::int16_t>((host_word >> 16U) & 0xFFFFU),
        static_cast<std::int16_t>(host_word & 0xFFFFU));
  }

  const auto iq = rf_fm_demod::runtime::mel_complex_to_float(samples);
  ASSERT_EQ(iq.size(), 4U);
  EXPECT_GT(rf_fm_demod::dsp::mean_square_power(iq), 0.1);

  rf_fm_demod::dsp::Demodulator demod;
  const auto demodulated = demod.demodulate(iq);
  ASSERT_EQ(demodulated.size(), 4U);
  EXPECT_NEAR(demodulated[1], 0.5F, 1e-4F);
}

} // namespace
