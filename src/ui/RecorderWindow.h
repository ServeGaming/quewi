#pragma once

#include "record/ShowRecorder.h"

#include <QElapsedTimer>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QComboBox;
class QFrame;
class QGridLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QTimer;
class QTreeWidget;

namespace quewi::ui {

class RecorderArmButton;
class RecorderMeter;
class RecorderRecordButton;

// "Record Show" — the window over record::ShowRecorder (see
// docs/dev/show-recorder.md). A sound engineer records the whole performance
// off the console as one multichannel file: pick the device and channels,
// name them, choose the folder (usually an external SSD), press Record.
//
// Built to be read from across a dark booth: one big button, one big clock,
// and nothing that pops up mid-show except the "Stop recording?" question.
//
// Non-modal. Closing the window while a take is rolling does NOT stop it —
// only Stop does. Metering starts when the window opens and ends when it
// closes (the recording, if any, carries on).
class RecorderWindow : public QWidget {
    Q_OBJECT
public:
    explicit RecorderWindow(record::ShowRecorder *rec, QWidget *parent = nullptr);
    ~RecorderWindow() override;

    // ── What the app can prefill ───────────────────────────────────────
    // MIDI input ports offered for MTC.
    void setMidiPorts(const QStringList &ports);
    // Fill Show / Console unless the engineer has typed their own.
    void setShowName(const QString &name);
    void setConsoleName(const QString &name);
    // Channel names by device channel (names[0] = channel 1), e.g. from the
    // Mix show. Fills the channels the engineer hasn't named.
    void setChannelNames(const QStringList &names);

    // ── Names from the desk ────────────────────────────────────────────
    // The window knows nothing about consoles: the app says whether one that
    // can report channel names is connected (and what to call it), answers
    // namesFromDeskRequested() and feeds the replies to applyDeskChannelName.
    //
    // Input n is desk channel deskFirstChannel() + n − 1, for when the USB /
    // Dante outputs don't start at desk channel 1.
    //
    // Going available asks for every row's name at once and fills only what
    // the engineer hasn't named (blank, or the "Ch n" placeholder). The
    // "Names from desk" button asks again and lets the answers replace what
    // was typed.
    void setDeskAvailable(bool available, const QString &deskName = {});
    bool deskAvailable() const { return m_deskAvailable; }
    int  deskFirstChannel() const;
    void setDeskFirstChannel(int channel);

    // ── Settings ───────────────────────────────────────────────────────
    // What Record would start with right now, read live from the fields.
    record::RecorderSettings settings() const;
    // Put these in the fields (the window does this itself on open, from
    // ShowRecorder::loadSettings()).
    void setSettings(const record::RecorderSettings &s);
    // Off = never call ShowRecorder::saveSettings (tests, previews).
    void setRemembersSettings(bool on) { m_remember = on; }
    // Replace the device list the picker shows (tests, previews). An empty
    // list goes back to ShowRecorder::inputDevices().
    void setDevices(const QVector<record::InputDevice> &devices);

    // Why Record is greyed out right now ("" = it isn't).
    QString whyNot() const;

    // Every channel that matters at digital silence (peak ≤ −90 dBFS) for
    // this long while metering → the "No signal on any channel" notice.
    static constexpr int   kSilenceNoticeMs = 3000;
    static constexpr float kSilenceFloor    = 3.1623e-5f;   // −90 dBFS
    static QString noSignalText();

public slots:
    void startRecording();
    // `confirm` asks "Stop recording?" first — the one question this window
    // ever asks mid-show.
    void stopRecording(bool confirm = true);
    void toggleRecording();
    // A manual marker now, named from the quick-name field (or "Marker n").
    void addMarker();

    // The desk's name for its channel `deskChannel` (1-based) — an answer
    // to namesFromDeskRequested, or the desk reporting a rename.
    void applyDeskChannelName(int deskChannel, const QString &name);
    // What the "Names from desk" button does.
    void pullNamesFromDesk();

signals:
    void recordingStateChanged(bool recording);
    // Please ask the desk for channels first … first + count − 1.
    void namesFromDeskRequested(int firstDeskChannel, int count);

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct ChannelRow {
        QWidget           *row = nullptr;
        RecorderArmButton *arm = nullptr;
        QLineEdit         *name = nullptr;
        RecorderMeter     *meter = nullptr;
    };
    struct DeviceMemory {            // what was armed / named, per device, this session
        QVector<bool> armed;
        QStringList   names;
    };
    enum class Notice { None, Info, Good, Warn, Error };

    QWidget *buildHeader();
    QWidget *buildSetup();
    QWidget *buildChannels();
    QWidget *buildMarkers();

    void reloadDevices();
    const record::InputDevice *currentDevice() const;
    void deviceChanged();
    void rebuildChannelRows(int count);
    void reflowChannels();
    void rememberDevice();
    void armOnly(int first, int last);          // 1-based, inclusive
    QVector<int> armedChannels() const;
    void updateChannelCount();
    void updateTimecodeFields();

    void settingsEdited(bool restartMonitor = false);
    void saveNow();
    void refreshReadiness();                    // whyNot, next file, disk
    void refreshDisk();
    void restartMonitoring();
    void tick();                                // ~30 Hz
    void applyState(record::ShowRecorder::State state);
    void setControlsLocked(bool locked);
    void showNotice(Notice kind, const QString &text, const QString &revealPath = {});
    void appendMarker(const record::Marker &m);
    void checkForSilence(const QVector<float> &levels);   // from tick()
    void applyDeskNames();                      // every row, from m_deskCache
    bool applyDeskNameToRow(int row, const QString &name);   // true = text changed
    void deskFirstChannelChanged();
    void refreshDeskButton();

    record::ShowRecorder *m_rec = nullptr;
    QVector<record::InputDevice> m_devices;
    QVector<record::InputDevice> m_deviceOverride;
    QHash<QByteArray, DeviceMemory> m_memory;
    QByteArray  m_shownDevice;
    QVector<ChannelRow> m_rows;
    QVector<int> m_rolling;                     // device channels in the take, file order
    QStringList m_prefillNames;
    QString     m_prefillShow;
    QString     m_prefillConsole;
    QStringList m_midiPorts;
    QString     m_wantedMtcPort;
    QString     m_revealPath;
    QString     m_whyNot;
    int         m_gridColumns = 0;
    int         m_ticks = 0;
    int         m_manualMarkers = 0;
    bool        m_loading = false;
    bool        m_remember = true;
    bool        m_recording = false;
    bool        m_locked = false;

    // Header
    RecorderRecordButton *m_recordButton = nullptr;
    QLabel      *m_tcCaption = nullptr;
    QLabel      *m_tcLock = nullptr;
    QLabel      *m_tc = nullptr;
    QLabel      *m_elapsed = nullptr;
    QLabel      *m_fileLine = nullptr;
    QLabel      *m_written = nullptr;
    QLabel      *m_dropouts = nullptr;
    QFrame      *m_notice = nullptr;
    QLabel      *m_noticeText = nullptr;
    QPushButton *m_noticeReveal = nullptr;

    // Setup
    QWidget     *m_setup = nullptr;
    QLabel      *m_lockNote = nullptr;
    QComboBox   *m_device = nullptr;
    QComboBox   *m_rate = nullptr;
    QComboBox   *m_format = nullptr;
    QLabel      *m_folder = nullptr;
    QPushButton *m_chooseFolder = nullptr;
    QLabel      *m_disk = nullptr;
    QLabel      *m_folderError = nullptr;
    QString      m_folderPath;
    QComboBox   *m_tcSource = nullptr;
    QComboBox   *m_tcRate = nullptr;
    QLabel      *m_tcDetailLabel = nullptr;
    QLineEdit   *m_freeRunStart = nullptr;
    QSpinBox    *m_ltcChannel = nullptr;
    QComboBox   *m_mtcPort = nullptr;
    QLabel      *m_tcHint = nullptr;
    QLineEdit   *m_show = nullptr;
    QLineEdit   *m_venue = nullptr;
    QLineEdit   *m_performance = nullptr;
    QLineEdit   *m_engineer = nullptr;
    QLineEdit   *m_console = nullptr;
    QPlainTextEdit *m_notes = nullptr;

    // Channels
    QLabel      *m_channelCount = nullptr;
    QPushButton *m_armAll = nullptr;
    QPushButton *m_armNone = nullptr;
    QPushButton *m_armFirst = nullptr;
    QScrollArea *m_channelScroll = nullptr;
    QWidget     *m_channelHost = nullptr;
    QGridLayout *m_channelGrid = nullptr;
    QLabel      *m_noChannels = nullptr;
    QPushButton *m_deskNames = nullptr;
    QSpinBox    *m_deskFirst = nullptr;
    bool         m_deskAvailable = false;
    QString      m_deskName;
    QHash<int, QString> m_deskCache;            // desk channel → the desk's name
    QStringList  m_deskFilled;                  // per row: the desk name we put there
    QSet<int>    m_deskForce;                   // rows whose next desk name may replace typing
    QElapsedTimer m_deskForceAge;               // since the button was pressed
    static constexpr int kDeskForceMs = 15000;
    QElapsedTimer m_silentFor;                 // since every channel went silent
    bool         m_silenceShown = false;

    // Markers
    QLabel      *m_markerCount = nullptr;
    QTreeWidget *m_markers = nullptr;
    QLabel      *m_markersEmpty = nullptr;
    QLineEdit   *m_markerName = nullptr;
    QPushButton *m_markerButton = nullptr;

    QTimer      *m_tick = nullptr;
    QTimer      *m_saveTimer = nullptr;
    QTimer      *m_monitorTimer = nullptr;
};

} // namespace quewi::ui
