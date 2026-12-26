#include <QFile>
#include <QJSEngine>
#include <QJsonValue>
#include <QTest>

namespace {
    class Utf8Size final : public QObject {
        Q_OBJECT
    public:
        using QObject::QObject;
        Q_INVOKABLE int byteLength(const QString& text) const { return static_cast<int>(text.toUtf8().size()); }
    };

    class RelayFixture final {
    public:
        RelayFixture()
            : encoder(&engine) {
            QFile source(QStringLiteral(":/activities/relay-cef.js"));
            if (!source.open(QIODevice::ReadOnly)) {
                error = source.errorString();
                return;
            }
            auto relay = QString::fromUtf8(source.readAll());
            relay.replace(QStringLiteral("__DRISCORD_ORIGIN__"), QStringLiteral("\"https://activities.example.test\""));
            relay.replace(QStringLiteral("__DRISCORD_MESSAGE_LIMIT__"), QStringLiteral("512"));
            if (relay.contains(QStringLiteral("__DRISCORD_"))) {
                error = QStringLiteral("Relay template placeholders were not replaced");
                return;
            }
            engine.globalObject().setProperty(QStringLiteral("relaySource"), relay);
            engine.globalObject().setProperty(QStringLiteral("utf8"), engine.newQObject(&encoder));
            ready = run(QStringLiteral(R"JS(
                var origin = 'https://activities.example.test';
                // The relay only needs byteLength of JSON.stringify output.
                // Qt supplies the actual UTF-8 byte count rather than JS length.
                function TextEncoder() {}
                TextEncoder.prototype.encode = function(text) {return {byteLength:utf8.byteLength(text)};};
                function createRelay(options = {}) {
                    const listeners = new Map(), posts = [], queries = [];
                    const window = {
                        postMessage(data,targetOrigin) {posts.push({data,targetOrigin});},
                        addEventListener(type,listener) {listeners.set(type,listener);},
                        cefQuery(request) {queries.push(request);}
                    };
                    window.top = options.top != null ? options.top : window;
                    if (options.noQuery) delete window.cefQuery;
                    const location = {origin:options.locationOrigin != null ? options.locationOrigin : origin};
                    const binder = eval(relaySource);
                    return {binder,listener:listeners.get('message'),posts,queries,window,
                        send(data,eventOptions = {}) {
                            this.listener({source:eventOptions.source != null ? eventOptions.source : window,
                                origin:eventOptions.origin != null ? eventOptions.origin : origin,data});
                        }};
                }
                function appMessage(type,requestId,extra = {}) {
                    return Object.assign({source:'driscord-activity-app',type,requestId},extra);
                }
                function decodeRequest(call) {return JSON.parse(call.request);}
            )JS"));
        }

        bool run(const QString& source) {
            const auto result = engine.evaluate(source);
            if (result.isError()) {
                error = result.toString();
                return false;
            }
            return true;
        }

        QJSValue value(const QString& expression) { return engine.evaluate(expression); }
        QJsonValue json(const QString& expression) { return QJsonValue::fromVariant(value(expression).toVariant()); }

        QJSEngine engine;
        Utf8Size encoder;
        QString error;
        bool ready = false;
    };
} // namespace

class RelayCefTest final : public QObject {
    Q_OBJECT
private slots:
    void initializesOnlyForTrustedTopLevelDocument() {
        RelayFixture fixture;
        QVERIFY2(fixture.ready, qPrintable(fixture.error));
        for (const auto& options : {QStringLiteral("{top:{}}"),
                                    QStringLiteral("{locationOrigin:'https://elsewhere.example'}"),
                                    QStringLiteral("{noQuery:true}")}) {
            QVERIFY2(fixture.run(QStringLiteral("var relay = createRelay(%1);").arg(options)),
                     qPrintable(fixture.error));
            QVERIFY(fixture.value(QStringLiteral("relay.binder")).isNull());
            QVERIFY(fixture.value(QStringLiteral("relay.listener")).isUndefined());
        }
        QVERIFY2(fixture.run(QStringLiteral("var relay = createRelay();")), qPrintable(fixture.error));
        QVERIFY(fixture.value(QStringLiteral("relay.binder")).isCallable());
        QVERIFY(fixture.value(QStringLiteral("relay.listener")).isCallable());
    }

    void queuesThreeReadsAndSubscribesBeforeFlushing() {
        RelayFixture fixture;
        QVERIFY2(fixture.ready, qPrintable(fixture.error));
        QVERIFY2(fixture.run(QStringLiteral(R"JS(
            var relay = createRelay();
            for (const [type,id] of [['getContext','context'],['readState','state'],['readSettings','settings']])
                relay.send(appMessage(type,id));
            relay.send(appMessage('readState','excess-read'));
            relay.send(appMessage('writeSettings','write-before-ready'));
        )JS")),
                 qPrintable(fixture.error));
        QCOMPARE(fixture.value(QStringLiteral("relay.queries.length")).toInt(), 0);
        QCOMPARE(fixture.value(QStringLiteral("relay.posts.length")).toInt(), 2);
        for (int i = 0; i < 2; ++i) {
            const auto post = fixture.value(QStringLiteral("relay.posts[%1]").arg(i));
            QCOMPARE(post.property(QStringLiteral("targetOrigin")).toString(),
                     QStringLiteral("https://activities.example.test"));
            const auto data = post.property(QStringLiteral("data"));
            QCOMPARE(data.property(QStringLiteral("source")).toString(), QStringLiteral("driscord-activity-host"));
            QCOMPARE(data.property(QStringLiteral("type")).toString(), QStringLiteral("error"));
            QCOMPARE(data.property(QStringLiteral("code")).toString(), QStringLiteral("not_ready"));
            QCOMPARE(data.property(QStringLiteral("message")).toString(),
                     QStringLiteral("The activity host is connecting."));
            QCOMPARE(data.property(QStringLiteral("requestId")).toString(),
                     i == 0 ? QStringLiteral("excess-read") : QStringLiteral("write-before-ready"));
        }
        QVERIFY2(fixture.run(QStringLiteral("relay.binder(''); relay.binder(null);")), qPrintable(fixture.error));
        QCOMPARE(fixture.value(QStringLiteral("relay.queries.length")).toInt(), 0);
        QVERIFY2(fixture.run(QStringLiteral("relay.binder('navigation-1');")), qPrintable(fixture.error));
        QCOMPARE(fixture.value(QStringLiteral("relay.queries.length")).toInt(), 4);
        QCOMPARE(fixture.json(QStringLiteral("decodeRequest(relay.queries[0])")),
                 fixture.json(QStringLiteral("({kind:'subscribe',navigation:'navigation-1'})")));
        QVERIFY(fixture.value(QStringLiteral("relay.queries[0].persistent")).toBool());
        QCOMPARE(fixture.json(QStringLiteral("relay.queries.slice(1).map(decodeRequest)")),
                 fixture.json(QStringLiteral(R"JS(
            [['getContext','context'],['readState','state'],['readSettings','settings']].map(([type,id]) =>
                ({kind:'request',navigation:'navigation-1',message:JSON.stringify(appMessage(type,id))}))
        )JS")));
        QVERIFY2(fixture.run(QStringLiteral("relay.binder('navigation-2');")), qPrintable(fixture.error));
        QCOMPARE(fixture.value(QStringLiteral("relay.queries.length")).toInt(), 4);
    }

    void forwardsOnlyAllowlistedSameWindowAndOriginMessages() {
        RelayFixture fixture;
        QVERIFY2(fixture.ready, qPrintable(fixture.error));
        QVERIFY2(fixture.run(QStringLiteral(R"JS(
            var relay = createRelay(); relay.binder('nav-current'); relay.queries.length = 0;
            var types = ['getContext','readState','readSettings','writeSettings','sendCommand','openAuthorization','runtimeRequest','publishPresentation','publishAudio','publishVideo','requestAudio'];
            var audioPayload = {token:'registration',volume:0,maximum:100,muted:true,ready:false};
            var videoPayload = {token:'registration',sourceId:'source-1',kind:'video',ready:true,width:1920,height:1080};
            var requestFor = (type,index) => appMessage(type,`id-${index}`,type === 'publishAudio' ? {payload:audioPayload} : type === 'publishVideo' ? {payload:videoPayload} : {});
            types.forEach((type,index) => relay.send(requestFor(type,index)));
        )JS")),
                 qPrintable(fixture.error));
        QCOMPARE(fixture.value(QStringLiteral("relay.queries.length")).toInt(), 11);
        QCOMPARE(fixture.json(QStringLiteral("relay.queries.map(decodeRequest)")), fixture.json(QStringLiteral(R"JS(
            types.map((type,index) => ({kind:'request',navigation:'nav-current',message:JSON.stringify(requestFor(type,index))}))
        )JS")));
        QVERIFY2(fixture.run(QStringLiteral(R"JS(
            relay.send(appMessage('sendCommand','foreign-source'),{source:{}});
            relay.send(appMessage('sendCommand','foreign-origin'),{origin:'https://evil.example'});
            relay.send(appMessage('requestAudio','foreign-audio-source'),{source:{}});
            relay.send(appMessage('requestAudio','foreign-audio-origin'),{origin:'https://evil.example'});
            relay.send(appMessage('publishAudio','foreign-audio-state-source',{payload:audioPayload}),{source:{}});
            relay.send(appMessage('publishAudio','foreign-audio-state-origin',{payload:audioPayload}),{origin:'https://evil.example'});
            relay.send(appMessage('publishVideo','foreign-video-state-source',{payload:videoPayload}),{source:{}});
            relay.send(appMessage('publishVideo','foreign-video-state-origin',{payload:videoPayload}),{origin:'https://evil.example'});
            relay.send(Object.assign(appMessage('sendCommand','wrong-app'),{source:'other-app'}));
            relay.send(appMessage('not-allowed','wrong-type'));
            relay.send({source:'driscord-activity-app',type:'sendCommand'});
            relay.send('not-an-object'); relay.send(null);
        )JS")),
                 qPrintable(fixture.error));
        QCOMPARE(fixture.value(QStringLiteral("relay.queries.length")).toInt(), 11);
    }

    void pictureInPictureRequestReachesNativeHostWithoutPayload() {
        RelayFixture fixture;
        QVERIFY2(fixture.ready, qPrintable(fixture.error));
        QVERIFY2(fixture.run(QStringLiteral(R"JS(
            var relay = createRelay(); relay.binder('nav-picture-in-picture');
            var request = {source:'driscord-activity-app',type:'requestPictureInPicture',requestId:'pip-1'};
            relay.send(request);
        )JS")),
                 qPrintable(fixture.error));
        QCOMPARE(fixture.value(QStringLiteral("relay.queries.length")).toInt(), 2);
        QCOMPARE(fixture.json(QStringLiteral("decodeRequest(relay.queries[1])")), fixture.json(QStringLiteral(R"JS(
            ({kind:'request',navigation:'nav-picture-in-picture',message:JSON.stringify(request)})
        )JS")));
        QVERIFY(
            fixture.value(QStringLiteral("JSON.parse(decodeRequest(relay.queries[1]).message).payload")).isUndefined());
    }

    void rejectsOversizedAndUnserializableMessages() {
        RelayFixture fixture;
        QVERIFY2(fixture.ready, qPrintable(fixture.error));
        QVERIFY2(fixture.run(QStringLiteral(R"JS(
            var relay = createRelay(); relay.binder('nav-current'); relay.queries.length = 0;
            relay.send(appMessage('sendCommand','too-large',{payload:'я'.repeat(300)}));
            var circular = appMessage('sendCommand','circular'); circular.self = circular;
            relay.send(circular);
        )JS")),
                 qPrintable(fixture.error));
        QCOMPARE(fixture.value(QStringLiteral("relay.queries.length")).toInt(), 0);
        QCOMPARE(fixture.value(QStringLiteral("relay.posts.length")).toInt(), 0);
    }

    void acceptsOnlyValidHostEnvelopesFromNativeSubscription() {
        RelayFixture fixture;
        QVERIFY2(fixture.ready, qPrintable(fixture.error));
        QVERIFY2(fixture.run(QStringLiteral(R"JS(
            var relay = createRelay(); relay.binder('nav-current');
            var subscription = relay.queries[0];
            subscription.onSuccess('not-json');
            subscription.onSuccess(JSON.stringify({source:'untrusted',type:'reply'}));
            subscription.onSuccess(JSON.stringify(null));
        )JS")),
                 qPrintable(fixture.error));
        QVERIFY(fixture.value(QStringLiteral("subscription.onSuccess")).isCallable());
        QCOMPARE(fixture.value(QStringLiteral("relay.posts.length")).toInt(), 0);
        QVERIFY2(fixture.run(QStringLiteral(R"JS(
            var reply = {source:'driscord-activity-host',type:'context',requestId:'context-1',data:{ok:true}};
            subscription.onSuccess(JSON.stringify(reply));
        )JS")),
                 qPrintable(fixture.error));
        QCOMPARE(fixture.json(QStringLiteral("relay.posts")),
                 fixture.json(QStringLiteral("[{data:reply,targetOrigin:origin}]")));
        QVERIFY2(fixture.run(QStringLiteral("subscription.onFailure();")), qPrintable(fixture.error));
        QCOMPARE(fixture.value(QStringLiteral("relay.posts.length")).toInt(), 1);
    }
};

QTEST_GUILESS_MAIN(RelayCefTest)
#include "test_relay_cef.moc"
