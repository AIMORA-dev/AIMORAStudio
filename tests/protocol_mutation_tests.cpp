// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include "aimora/studio/protocol/frame_codec.hpp"
#include "aimora/studio/protocol/service_message.hpp"

#include <QJsonDocument>
#include <QRandomGenerator>
#include <QtTest>
#include <array>

namespace protocol = aimora::studio::protocol;

namespace {

[[nodiscard]] protocol::ClientLimits mutationLimits() {
    protocol::ClientLimits limits;
    limits.maxControlFrameBytes = 1024;
    limits.maxBinaryFrameBytes = 4096;
    limits.maxWindowBytes = 4096;
    return limits;
}

[[nodiscard]] QString frameInvariantError(const QByteArray& input) {
    const auto limits = mutationLimits();
    QByteArray remainder = input;
    const auto decoded = protocol::takeFrame(remainder, limits);
    if (decoded.status != protocol::FrameDecodeStatus::Complete) {
        if (decoded.frame.has_value() || remainder != input) {
            return QStringLiteral(
                "Rejected or incomplete frame consumed input or returned a frame.");
        }
        if (decoded.status != protocol::FrameDecodeStatus::NeedMoreData &&
            (decoded.errorCode.isEmpty() || decoded.message.isEmpty())) {
            return QStringLiteral("Rejected frame has no diagnostic.");
        }
        return {};
    }
    if (!decoded.frame.has_value() || !decoded.errorCode.isEmpty() || !decoded.message.isEmpty()) {
        return QStringLiteral("Complete frame has inconsistent result state.");
    }
    const auto& frame = *decoded.frame;
    const auto limit = frame.kind == protocol::FrameKind::Control ? limits.maxControlFrameBytes
                                                                  : limits.maxBinaryFrameBytes;
    if (frame.payload.size() > limit) {
        return QStringLiteral("Decoded frame exceeds its negotiated limit.");
    }
    const QByteArray encoded = protocol::encodeFrame(frame, limits);
    if (encoded.isEmpty() || encoded + remainder != input) {
        return QStringLiteral("Decoded frame did not consume exactly one wire prefix.");
    }
    QString code;
    QString message;
    if (frame.kind == protocol::FrameKind::Control) {
        const auto object = protocol::decodeControlMessage(frame, &code, &message);
        if (!object && (code.isEmpty() || message.isEmpty())) {
            return QStringLiteral("Invalid control JSON has no diagnostic.");
        }
        if (object) {
            QString responseError;
            const auto response = protocol::parseResponse(*object, &responseError);
            if (!response && responseError.isEmpty()) {
                return QStringLiteral("Invalid response envelope has no diagnostic.");
            }
            if (response && (response->requestId.trimmed().isEmpty() ||
                             response->ok == response->failure.has_value())) {
                return QStringLiteral("Accepted response has inconsistent success/error state.");
            }
        }
    } else {
        const auto binary = protocol::decodeBinaryPayload(frame, &code, &message);
        if (!binary && (code.isEmpty() || message.isEmpty())) {
            return QStringLiteral("Invalid binary metadata has no diagnostic.");
        }
        if (binary) {
            const protocol::ServiceFrame canonical{
                protocol::FrameKind::Binary,
                protocol::encodeBinaryPayload(binary->metadata, binary->data)};
            const auto roundTrip = protocol::decodeBinaryPayload(canonical);
            if (!roundTrip || roundTrip->metadata != binary->metadata ||
                roundTrip->data != binary->data) {
                return QStringLiteral("Binary metadata/data changed during canonical round trip.");
            }
        }
    }
    return {};
}

[[nodiscard]] QList<QByteArray> wireSeeds() {
    const auto version =
        QString::fromLatin1(protocol::generated::protocolVersion.data(),
                            static_cast<qsizetype>(protocol::generated::protocolVersion.size()));
    const QJsonObject response{{QStringLiteral("protocol_version"), version},
                               {QStringLiteral("request_id"), QStringLiteral("drawing-edit")},
                               {QStringLiteral("ok"), true},
                               {QStringLiteral("result"), QJsonObject{}}};
    const QJsonObject failure{
        {QStringLiteral("protocol_version"), version},
        {QStringLiteral("request_id"), QStringLiteral("drawing-edit")},
        {QStringLiteral("ok"), false},
        {QStringLiteral("error"),
         QJsonObject{{QStringLiteral("code"), QStringLiteral("STALE_REVISION")},
                     {QStringLiteral("message"), QStringLiteral("Refresh the drawing.")}}}};
    return {protocol::encodeControlMessage(response, mutationLimits()),
            protocol::encodeControlMessage(failure, mutationLimits()),
            protocol::encodeFrame({protocol::FrameKind::Control, QByteArrayLiteral("[]")},
                                  mutationLimits()),
            protocol::encodeFrame({protocol::FrameKind::Control, QByteArray{}}, mutationLimits()),
            protocol::encodeFrame(
                {protocol::FrameKind::Binary,
                 protocol::encodeBinaryPayload({{QStringLiteral("units"), QStringLiteral("V")}},
                                               QByteArray::fromHex("0001ff000203"))},
                mutationLimits())};
}

} // namespace

class ProtocolMutationTests final : public QObject {
    Q_OBJECT

  private slots:
    void unsupportedKindsCannotBeEncoded();
    void everyFragmentBoundaryPreservesTheFollowingFrame();
    void headerByteMutationsPreserveDecoderState();
    void boundedDeterministicPayloadMutations();
    void binaryMetadataLengthsRejectTruncation();
    void responseBranchesAndDiagnosticsAreUnambiguous();
};

void ProtocolMutationTests::unsupportedKindsCannotBeEncoded() {
    for (unsigned int value = 0; value < 256; ++value) {
        // Every uint8_t value is representable by this fixed-underlying enum; exercise encoder
        // rejection. NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
        const auto kind = static_cast<protocol::FrameKind>(value);
        const QByteArray encoded =
            protocol::encodeFrame({kind, QByteArrayLiteral("{}")}, mutationLimits());
        const bool supported =
            kind == protocol::FrameKind::Control || kind == protocol::FrameKind::Binary;
        QCOMPARE(!encoded.isEmpty(), supported);
    }
}

void ProtocolMutationTests::everyFragmentBoundaryPreservesTheFollowingFrame() {
    const QByteArray following = protocol::encodeControlMessage(QJsonObject{}, mutationLimits());
    for (const auto& wire : wireSeeds()) {
        QVERIFY(!wire.isEmpty());
        for (qsizetype split = 0; split < wire.size(); ++split) {
            QByteArray buffer = wire.first(split);
            const QByteArray prefix = buffer;
            const auto incomplete = protocol::takeFrame(buffer, mutationLimits());
            QCOMPARE(incomplete.status, protocol::FrameDecodeStatus::NeedMoreData);
            QVERIFY(!incomplete.frame.has_value());
            QCOMPARE(buffer, prefix);
            buffer.append(wire.sliced(split));
            buffer.append(following);
            const QString error = frameInvariantError(buffer);
            QVERIFY2(error.isEmpty(), qPrintable(error));
            const auto decoded = protocol::takeFrame(buffer, mutationLimits());
            QCOMPARE(decoded.status, protocol::FrameDecodeStatus::Complete);
            QCOMPARE(buffer, following);
            QCOMPARE(protocol::takeFrame(buffer, mutationLimits()).status,
                     protocol::FrameDecodeStatus::Complete);
            QVERIFY(buffer.isEmpty());
        }
    }
}

void ProtocolMutationTests::headerByteMutationsPreserveDecoderState() {
    for (const auto& seed : wireSeeds()) {
        for (qsizetype offset = 0; offset < protocol::generated::frameHeaderBytes; ++offset) {
            for (unsigned int value = 0; value < 256; ++value) {
                QByteArray mutated = seed;
                mutated[offset] = static_cast<char>(value);
                const QString error = frameInvariantError(mutated);
                QVERIFY2(error.isEmpty(), qPrintable(error));
            }
        }
    }
}

void ProtocolMutationTests::boundedDeterministicPayloadMutations() {
    QRandomGenerator generator{0x4652414dU};
    const auto seeds = wireSeeds();
    for (quint32 sample = 0; sample < 10000; ++sample) {
        QByteArray mutated = seeds.at(static_cast<qsizetype>(sample) % seeds.size());
        const quint32 count = 1U + generator.bounded(16U);
        for (quint32 change = 0; change < count; ++change) {
            const auto offset =
                static_cast<qsizetype>(generator.bounded(static_cast<quint32>(mutated.size())));
            mutated[offset] = static_cast<char>(generator.bounded(256U));
        }
        if (sample % 3U == 0U) {
            mutated.truncate(static_cast<qsizetype>(
                generator.bounded(static_cast<quint32>(mutated.size() + 1))));
        }
        const QString error = frameInvariantError(mutated);
        QVERIFY2(error.isEmpty(), qPrintable(error));

        // Wrap the same bytes in a valid header so mutations also reach both payload parsers.
        for (const auto kind : {protocol::FrameKind::Control, protocol::FrameKind::Binary}) {
            const auto framed = protocol::encodeFrame({kind, mutated}, mutationLimits());
            const QString payloadError = frameInvariantError(framed);
            QVERIFY2(payloadError.isEmpty(), qPrintable(payloadError));
        }
    }
}

void ProtocolMutationTests::binaryMetadataLengthsRejectTruncation() {
    const QByteArray payload =
        protocol::encodeBinaryPayload(QJsonObject{}, QByteArray::fromHex("00ff0100"));
    for (qsizetype size = 0; size < 6; ++size) {
        QString code;
        QString message;
        QVERIFY(!protocol::decodeBinaryPayload(
            {protocol::FrameKind::Binary, payload.first(size)}, &code, &message));
        QVERIFY(!code.isEmpty());
        QVERIFY(!message.isEmpty());
    }
    for (const auto kind : {protocol::FrameKind::Control, protocol::FrameKind::Binary}) {
        const auto wire =
            protocol::encodeFrame({kind, QByteArray(4, static_cast<char>(0xff))}, mutationLimits());
        const QString error = frameInvariantError(wire);
        QVERIFY2(error.isEmpty(), qPrintable(error));
    }
}

void ProtocolMutationTests::responseBranchesAndDiagnosticsAreUnambiguous() {
    const auto seeds = wireSeeds();
    QByteArray successWire = seeds[0];
    QByteArray failureWire = seeds[1];
    const auto successFrame = protocol::takeFrame(successWire, mutationLimits());
    const auto failureFrame = protocol::takeFrame(failureWire, mutationLimits());
    QVERIFY(successFrame.frame.has_value());
    QVERIFY(failureFrame.frame.has_value());
    const auto success = protocol::decodeControlMessage(*successFrame.frame);
    const auto failure = protocol::decodeControlMessage(*failureFrame.frame);
    QVERIFY(success.has_value());
    QVERIFY(failure.has_value());
    QString diagnostic = QStringLiteral("Previous rejected input");
    QVERIFY(protocol::parseResponse(*success, &diagnostic).has_value());
    QVERIFY(diagnostic.isEmpty());
    for (const auto& seed : {*success, *failure}) {
        QJsonObject contradictory = seed;
        contradictory.insert(seed.value(QStringLiteral("ok")).toBool() ? QStringLiteral("error")
                                                                       : QStringLiteral("result"),
                             QJsonObject{});
        QVERIFY(!protocol::parseResponse(contradictory, &diagnostic).has_value());
        QVERIFY(!diagnostic.isEmpty());
        QVERIFY(protocol::parseResponse(seed, &diagnostic).has_value());
        QVERIFY(diagnostic.isEmpty());
    }
    for (const QJsonValue& details : {QJsonValue{QJsonValue::Null},
                                      QJsonValue{true},
                                      QJsonValue{12},
                                      QJsonValue{QStringLiteral("invalid")},
                                      QJsonValue{QJsonArray{}}}) {
        QJsonObject malformed = *failure;
        QJsonObject error = malformed.value(QStringLiteral("error")).toObject();
        error.insert(QStringLiteral("details"), details);
        malformed.insert(QStringLiteral("error"), error);
        QVERIFY(!protocol::parseResponse(malformed, &diagnostic).has_value());
        QVERIFY(!diagnostic.isEmpty());
    }
    QJsonObject detailed = *failure;
    QJsonObject error = detailed.value(QStringLiteral("error")).toObject();
    const QJsonObject details{{QStringLiteral("revision"), QStringLiteral("drawing.revision")}};
    error.insert(QStringLiteral("details"), details);
    detailed.insert(QStringLiteral("error"), error);
    const auto parsed = protocol::parseResponse(detailed, &diagnostic);
    QVERIFY(parsed.has_value());
    QVERIFY(parsed->failure.has_value());
    QCOMPARE(parsed->failure->details, details);
    QVERIFY(diagnostic.isEmpty());
}

QTEST_APPLESS_MAIN(ProtocolMutationTests)
#include "protocol_mutation_tests.moc"
