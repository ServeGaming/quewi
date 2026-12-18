#pragma once

// A made-up take for the Recording window's tests: every RecordingSession call is
// overridden (no audio, no files). open("stub:<stems>[:<minutes>]"). The
// "stub.*" dynamic properties a test sets / reads are listed in the .cpp.

#include "record/RecordingSession.h"

#include <memory>

namespace quewi::record::testing {

class FakeRecordingSession : public RecordingSession {
public:
    explicit FakeRecordingSession(QObject *parent = nullptr);
    ~FakeRecordingSession() override;

    bool open(const QString &path, QString *error = nullptr) override;
    void close() override;
    bool isOpen() const override;
    QString wavPath() const override;
    QString sidecarPath() const override;
    const TakeMeta &meta() const override;
    int sampleRate() const override;
    qint64 frames() const override;
    double seconds() const override;
    QString timecodeAt(qint64 sample) const override;

    int stemCount() const override;
    const StemMix &stem(int i) const override;
    void setStem(int i, const StemMix &s) override;
    bool peaks(int stem, qint64 from, qint64 to, int buckets, QVector<float> *minMax) const override;
    double peakCacheProgress() const override;

    bool isDirty() const override;
    bool save(QString *error = nullptr) override;
    QUndoStack *undoStack() const override;

    void play(qint64 fromSample) override;
    void stop() override;
    bool isPlaying() const override;
    qint64 playhead() const override;
    void setLoop(qint64 from, qint64 to) override;
    void setOutputDevice(const QByteArray &deviceId) override;
    QVector<float> takeLevels() override;

    void openStemInEditor(int stem, qint64 from, qint64 to,
                          std::function<void(std::shared_ptr<audio::AudioEditorModel>)> ready,
                          std::function<void(double)> progress = {}) override;
    void commitStemEdits(int stem, const audio::AudioEditorModel &model) override;
    void clearStemEdits(int stem) override;

    QString whyNotExport(const ExportRequest &r) const override;
    void startExport(const ExportRequest &r) override;
    void cancelExport() override;
    bool isExporting() const override;
    void startMakeCueFile(qint64 from, qint64 to, const QString &path) override;

private:
    struct FakeImpl;
    std::unique_ptr<FakeImpl> f;
};

} // namespace quewi::record::testing
