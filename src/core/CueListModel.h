#pragma once

#include "core/CueList.h"

#include <QAbstractItemModel>
#include <QHash>
#include <QPair>
#include <QPointer>
#include <QSet>
#include <QUuid>

namespace quewi::cues { class Cue; }

namespace quewi::core {

// Bridges a CueList to a QTreeView / QListView. Flat for now (no group
// children); will become hierarchical when group cues land in Phase 6.
class CueListModel : public QAbstractItemModel {
    Q_OBJECT
public:
    enum Column {
        ColumnState = 0,    // colored dot (cue color, or armed indicator)
        ColumnNumber,
        ColumnType,
        ColumnName,
        ColumnPreWait,
        ColumnPostWait,
        ColumnNotes,
        // Optional columns — toggle via Preferences. The model always has
        // them; the view hides them based on QSettings.
        ColumnGain,        // audio cues only
        ColumnPan,         // audio cues only
        ColumnFadeIn,      // audio cues only
        ColumnFadeOut,     // audio cues only
        ColumnOutput,      // audio cues only
        ColumnTarget,      // control cues
        ColumnHost,        // OSC cues
        ColumnPort,        // OSC cues
        ColumnFile,        // audio / video cues
        ColumnLevel,       // live VU bar for running audio cues
        ColumnPlaysOn,     // shared shows: where the cue plays (Part 3)
        ColumnCount,
    };

    // For the column-picker UI. Returns the user-friendly label and the
    // QSettings key suffix for each optional column. Optional columns
    // are those after ColumnNotes; the rest are always shown.
    static QString columnLabel(int column);
    static QString columnSettingsKey(int column);
    static bool    columnIsOptional(int column);

    enum Role {
        CueIdRole = Qt::UserRole + 1,
        CuePointerRole,
        PeakLeftRole,    // float 0..1 — for ColumnLevel painter
        PeakRightRole,
    };

    explicit CueListModel(QObject *parent = nullptr);
    ~CueListModel() override;

    void setCueList(CueList *list);
    CueList *cueList() const { return m_list.data(); }

    // Drives the state-color column. Cues whose ids are in `running` show
    // a green indicator; in `loaded` show blue; otherwise the existing
    // armed/disarmed grey is used. Call from the UI ~30 Hz.
    void setRunningCueIds(const QSet<QUuid> &running);
    // The view's zoom: the number / wait columns' own font follows it.
    void setFontScale(double scale);
    void setLoadedCueIds(const QSet<QUuid> &loaded);

    // Peak levels keyed by cue id. Polled from the audio engine at
    // ~30 Hz; the model stores a small cue-id → (peakL, peakR) hash
    // and emits dataChanged on the level column whenever it lands.
    void setPeakLevels(const QHash<QUuid, QPair<float, float>> &peaks);

    // Painted 14×14 icon for a cue type-key. Cached per type.
    static QPixmap iconForType(const QString &typeKey);

    cues::Cue *cueAt(const QModelIndex &index) const;
    QModelIndex indexForCue(const cues::Cue *cue, int column = 0) const;

    // QAbstractItemModel
    QModelIndex index(int row, int column, const QModelIndex &parent = {}) const override;
    QModelIndex parent(const QModelIndex &) const override;
    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    Qt::DropActions supportedDropActions() const override { return Qt::MoveAction; }
    QStringList    mimeTypes() const override;
    QMimeData     *mimeData(const QModelIndexList &indexes) const override;

private slots:
    void onAboutToInsert(int row);
    void onInserted(int row);
    void onAboutToRemove(int row);
    void onRemoved(int row);
    void onCueChanged(int row);

private:
    void connectList();
    void disconnectList();

    QPointer<CueList> m_list;
    QSet<QUuid>       m_runningIds;
    double            m_fontScale = 1.0;
    QSet<QUuid>       m_loadedIds;
    QHash<QUuid, QPair<float, float>> m_peaks;
};

} // namespace quewi::core
