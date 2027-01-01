// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/protocol/frame_codec.hpp"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

int main() {
    using namespace aimora::studio::protocol;
    std::size_t inputs = 0;
    const auto exercise = [&inputs](const QByteArray& payload) {
        static_cast<void>(
            LLVMFuzzerTestOneInput(reinterpret_cast<const std::uint8_t*>(payload.constData()),
                                   static_cast<std::size_t>(payload.size())));
        ++inputs;
    };
    const QJsonObject response{{QStringLiteral("id"), QStringLiteral("request")},
                               {QStringLiteral("ok"), true},
                               {QStringLiteral("result"), QJsonObject{}}};
    const std::array<QByteArray, 5> seeds{
        QByteArray{},
        QByteArray{"{}"},
        QByteArray{"{\"ok\":true,\"error\":{}}"},
        encodeControlMessage(response),
        encodeFrame(ServiceFrame{FrameKind::Binary,
                                 encodeBinaryPayload(QJsonObject{}, QByteArray{"binary"})})};
    for (const auto& seed : seeds) {
        exercise(seed);
        for (qsizetype length = 0; length < seed.size(); ++length) {
            exercise(seed.first(length));
        }
        for (qsizetype index = 0; index < seed.size(); ++index) {
            QByteArray mutated = seed;
            mutated[index] = static_cast<char>(static_cast<unsigned char>(mutated[index]) ^ 0xffU);
            exercise(mutated);
        }
        exercise(seed + seed);
    }
    std::uint32_t state = 0x6d2b79f5U;
    const std::array<qsizetype, 6> boundarySizes{
        4095, 4096, 65535, 65536, 1024 * 1024 - 1, 1024 * 1024};
    for (const qsizetype length : boundarySizes) {
        exercise(QByteArray(length, '\0'));
        exercise(QByteArray(length, static_cast<char>(0xff)));
        QByteArray binary = encodeBinaryPayload(QJsonObject{}, QByteArray(length, 'x'));
        exercise(binary);
        if (!binary.isEmpty()) {
            binary[0] = static_cast<char>(0xff);
            exercise(binary);
        }
    }
    const auto nextByte = [&state]() {
        state ^= state << 13U;
        state ^= state >> 17U;
        state ^= state << 5U;
        return static_cast<char>(state & 0xffU);
    };
    for (int inputIndex = 0; inputIndex < 10000; ++inputIndex) {
        QByteArray payload(inputIndex % 1025, '\0');
        for (char& byte : payload) {
            byte = nextByte();
        }
        exercise(payload);
    }
    std::cout << "Protocol boundary corpus passed " << inputs << " inputs\n";
    return 0;
}
