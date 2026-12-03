// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/protocol/frame_codec.hpp"
#include "aimora/studio/protocol/service_message.hpp"

#include <QJsonDocument>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    // Bound each invocation independently of the corpus runner's configuration.
    constexpr std::size_t maximumInputBytes = 1024 * 1024;
    if (size > maximumInputBytes) {
        return 0;
    }
    using namespace aimora::studio::protocol;
    const QByteArray payload{reinterpret_cast<const char*>(data), static_cast<qsizetype>(size)};
    const auto inspectFrame = [](const ServiceFrame& frame) {
        QString error;
        QString message;
        if (const auto object = decodeControlMessage(frame, &error, &message)) {
            static_cast<void>(parseResponse(*object, &message));
        }
        static_cast<void>(decodeBinaryPayload(frame, &error, &message));
    };
    const auto inspectDecoded = [&inspectFrame](const FrameDecodeResult& decoded) {
        if (decoded.status != FrameDecodeStatus::Complete) {
            if (decoded.frame) {
                std::abort();
            }
            return;
        }
        if (!decoded.frame) {
            std::abort();
        }
        inspectFrame(*decoded.frame);
        QByteArray encoded = encodeFrame(*decoded.frame);
        const auto roundTrip = takeFrame(encoded);
        if (roundTrip.status != FrameDecodeStatus::Complete || !roundTrip.frame ||
            !encoded.isEmpty() || roundTrip.frame->kind != decoded.frame->kind ||
            roundTrip.frame->payload != decoded.frame->payload) {
            std::abort();
        }
    };
    inspectFrame(ServiceFrame{FrameKind::Control, payload});
    inspectFrame(ServiceFrame{FrameKind::Binary, payload});
    const auto document = QJsonDocument::fromJson(payload);
    if (document.isObject()) {
        static_cast<void>(parseResponse(document.object()));
    }
    QByteArray buffer;
    const qsizetype split = payload.size() / 2;
    buffer.append(payload.first(split));
    auto decoded = takeFrame(buffer);
    inspectDecoded(decoded);
    buffer.append(payload.sliced(split));
    // A finite frame count prevents a malformed decoder from spinning forever.
    for (int frameIndex = 0; frameIndex < 64 && !buffer.isEmpty(); ++frameIndex) {
        const qsizetype previousSize = buffer.size();
        decoded = takeFrame(buffer);
        inspectDecoded(decoded);
        if (decoded.status != FrameDecodeStatus::Complete) {
            break;
        }
        if (buffer.size() >= previousSize) {
            std::abort();
        }
    }
    return 0;
}
