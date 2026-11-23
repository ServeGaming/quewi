#include <QCoreApplication>
#include <QSignalSpy>
#include <QTest>

#include <QUdpSocket>

#include "osc/OscCodec.h"
#include "osc/OscEngine.h"

using namespace quewi::osc;

// End-to-end test: bind a UDP listener, fire a packet at it, verify the
// inbound dispatcher matches the address pattern and invokes the handler.
class OscLoopbackTests : public QObject {
    Q_OBJECT
private slots:
    void udpRoundTripDispatchesByPattern()
    {
        OscEngine engine;
        // Bind ANY free port and ask the engine which one it got. A hardcoded
        // port can land in a Windows-reserved/excluded range (Hyper-V/WSL/
        // Docker grab dynamic ranges) and fail to bind — which has nothing to
        // do with the dispatch path this test exercises.
        QVERIFY(engine.listenUdp(0));
        const quint16 port = engine.udpPort();
        QVERIFY(port != 0);

        bool received = false;
        QString gotAddress;
        engine.subscribe(QStringLiteral("/cue/{go,stop}"), [&](const Message &m) {
            received = true;
            gotAddress = m.address;
        });

        Destination dest;
        dest.host = QStringLiteral("127.0.0.1");
        dest.port = port;
        dest.transport = Destination::Udp;

        Message msg;
        msg.address = QStringLiteral("/cue/go");
        msg.args.push_back(Argument::i(42));

        QVERIFY(engine.send(dest, msg));

        // Pump the event loop until the datagram arrives and the pattern
        // "/cue/{go,stop}" matches "/cue/go", invoking the handler.
        QTRY_VERIFY_WITH_TIMEOUT(received, 2000);
        QCOMPARE(gotAddress, QStringLiteral("/cue/go"));
    }

    // A reply must come FROM the port the client sent to: a client on a
    // connected UDP socket (iPad remotes on NWConnection) drops anything
    // else, so it saw GO work but never got an answer.
    void repliesComeFromTheListeningPort()
    {
        OscEngine engine;
        QVERIFY(engine.listenUdp(0));
        const quint16 port = engine.udpPort();
        engine.subscribe(QStringLiteral("/ask"), [&](const Message &) {
            Destination to;
            to.host = engine.lastSenderHost();
            to.port = engine.lastSenderPort();
            to.transport = Destination::Udp;
            Message reply;
            reply.address = QStringLiteral("/answer");
            QVERIFY(engine.sendReply(to, reply));
        });
        QUdpSocket client;
        QVERIFY(client.bind(QHostAddress::LocalHost, 0));
        Message ask;
        ask.address = QStringLiteral("/ask");
        client.writeDatagram(Codec::encode(ask), QHostAddress::LocalHost, port);
        QTRY_VERIFY_WITH_TIMEOUT(client.hasPendingDatagrams(), 3000);
        QByteArray data;
        data.resize(int(client.pendingDatagramSize()));
        QHostAddress from;
        quint16 fromPort = 0;
        client.readDatagram(data.data(), data.size(), &from, &fromPort);
        QCOMPARE(fromPort, port);
    }
};

QTEST_MAIN(OscLoopbackTests)
#include "test_osc_loopback.moc"
