// The Inspector's New design (View → Inspector Design → New).
//
// Classic and New are the same controls: every field, signal, undo step and
// torn-off section is the one the Inspector's constructor built. This file
// only re-dresses them, once, right after they're built:
//
//   * a header card: the type as a badge, the cue's number large, its name
//     beside it on up to two lines, the cue's colour down the left edge;
//   * the common fields in three rows (number + name, the two waits,
//     continue + armed) instead of six;
//   * one label column, the same width in every section, so the fields line
//     up from the top of the panel to the bottom;
//   * flat sections under a quiet capital heading and a hairline, instead of
//     boxes inside the panel;
//   * larger, heavier type for the values you look for in the dark (waits,
//     level, fades, targets, the file's name), tighter fields so more fits;
//   * notes last, full width.
//
// Nothing here runs for Classic. If New is dropped, delete this file, the
// "New design" block in Inspector.h and the three `m_design == Design::New`
// calls in Inspector.cpp.

#include "ui/Inspector.h"

#include "ui/ElidedLabel.h"
#include "ui/Theme.h"

#include "audio/AudioCue.h"
#include "cues/Cue.h"
#include "video/VideoCue.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStyle>
#include <QVBoxLayout>

namespace quewi::ui {

namespace {

constexpr int kLabelColumn = 86;   // every form's label column, in px

// 12 rather than 12.00, 3.5 rather than 3.50.
QString shortNumber(double n)
{
    QString s = QString::number(n, 'f', 2);
    while (s.endsWith(QLatin1Char('0'))) s.chop(1);
    if (s.endsWith(QLatin1Char('.'))) s.chop(1);
    return s;
}

QString styleSheetFor(const Theme::Tokens &tk)
{
    QString s = QStringLiteral(R"(
#inspectorBody QLabel { color: @ink60; font-size: 12px; }
#inspectorBody QLabel#ndLabel { color: @ink60; font-size: 12px; font-weight: 500; }
#inspectorBody QLabel#ndCaption { color: @ink40; font-size: 11px; font-weight: 600; }

#inspectorBody QLabel#ndBadge {
    color: @accentHover; border: 1px solid @accentSoft; border-radius: 3px;
    padding: 2px 8px; font-size: 11px; font-weight: 700; letter-spacing: 0.12em;
}
#inspectorBody QLabel#ndState {
    color: @inkOnAccent; background: @warn; border-radius: 3px;
    padding: 2px 8px; font-size: 11px; font-weight: 700; letter-spacing: 0.10em;
}
#inspectorBody QLabel#ndNumber { color: @ink100; font-size: 30px; font-weight: 700; }
#inspectorBody QLabel#ndName { color: @ink100; font-size: 17px; font-weight: 600; }
#inspectorBody QLabel#ndName[unnamed="true"] { color: @ink40; font-weight: 500; }
#inspectorBody QLabel#ndFile { color: @ink100; font-size: 15px; font-weight: 600; }
#inspectorBody QLabel#ndFile[unnamed="true"] { color: @ink40; font-weight: 500; }

#inspectorBody QLineEdit, #inspectorBody QSpinBox, #inspectorBody QDoubleSpinBox,
#inspectorBody QComboBox, #inspectorBody QPlainTextEdit {
    font-size: 14px; padding: 4px 8px; min-height: 24px;
}
#inspectorBody QLineEdit[ndKey="true"], #inspectorBody QSpinBox[ndKey="true"],
#inspectorBody QDoubleSpinBox[ndKey="true"], #inspectorBody QComboBox[ndKey="true"] {
    font-size: 15px; font-weight: 600; color: @ink100;
}
#inspectorBody QLineEdit[ndPath="true"] { font-size: 12px; color: @ink60; }
#inspectorBody QPushButton { padding: 5px 12px; }
#inspectorBody QCheckBox { font-size: 13px; }

#inspectorBody QGroupBox {
    background: transparent; border: none; border-top: 1px solid @divider; border-radius: 0;
    margin-top: 42px; padding: 10px 0 0 0;
    color: @ink60; font-size: 11px; font-weight: 700; letter-spacing: 0.14em;
}
#inspectorBody QGroupBox::title {
    subcontrol-origin: margin; subcontrol-position: top left;
    left: 0; top: 20px; padding: 0; background: transparent; color: @ink60;
}
#inspectorBody QGroupBox QGroupBox { margin-top: 32px; }
#inspectorBody QGroupBox QGroupBox::title { top: 10px; }
)");
    const QList<QPair<QString, QColor>> map = {
        { QStringLiteral("@ink100"), tk.ink100 }, { QStringLiteral("@ink60"), tk.ink60 },
        { QStringLiteral("@ink40"), tk.ink40 }, { QStringLiteral("@inkOnAccent"), tk.inkOnAccent },
        { QStringLiteral("@accentHover"), tk.accentHover }, { QStringLiteral("@accentSoft"), tk.accentSoft },
        { QStringLiteral("@warn"), tk.warn }, { QStringLiteral("@divider"), tk.divider },
    };
    for (const auto &[key, colour] : map) s.replace(key, colour.name());
    return s;
}

// The row's label and field out of the form, the field kept (it goes into a
// new row), the label deleted.
void takeFormRow(QFormLayout *form, QWidget *field)
{
    const QFormLayout::TakeRowResult row = form->takeRow(field);
    if (row.labelItem) {
        delete row.labelItem->widget();
        delete row.labelItem;
    }
    delete row.fieldItem;   // the item, not the widget
}

void repolish(QWidget *w)
{
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}

} // namespace

void Inspector::applyNewDesign()
{
    auto *outer = qobject_cast<QVBoxLayout *>(m_inspectorBody->layout());
    if (!outer || !m_headerForm) return;
    outer->setContentsMargins(16, 14, 16, 18);
    outer->setSpacing(0);

    // ── Header card ──────────────────────────────────────────────────
    // Classic's first row (type label, Color, ✕) goes; the type label stays
    // alive, hidden, because rebuild() still writes to it.
    delete outer->takeAt(0);
    m_typeLabel->hide();

    m_ndHeader = new QWidget(m_inspectorBody);
    m_ndHeader->setObjectName(QStringLiteral("ndHeader"));
    m_ndHeader->setAttribute(Qt::WA_StyledBackground, true);
    auto *hv = new QVBoxLayout(m_ndHeader);
    hv->setContentsMargins(14, 10, 10, 12);
    hv->setSpacing(6);

    auto *top = new QHBoxLayout();
    top->setContentsMargins(0, 0, 0, 0);
    top->setSpacing(6);
    m_ndBadge = new QLabel(m_ndHeader);
    m_ndBadge->setObjectName(QStringLiteral("ndBadge"));
    m_ndState = new QLabel(tr("DISARMED"), m_ndHeader);
    m_ndState->setObjectName(QStringLiteral("ndState"));
    m_ndState->setToolTip(tr("GO skips this cue. Tick Armed to bring it back."));
    m_colorChip->setFixedWidth(84);
    top->addWidget(m_ndBadge, 0, Qt::AlignVCenter);
    top->addWidget(m_ndState, 0, Qt::AlignVCenter);
    top->addStretch(1);
    top->addWidget(m_colorChip);
    top->addWidget(m_colorClear);
    hv->addLayout(top);

    auto *title = new QHBoxLayout();
    title->setContentsMargins(0, 0, 0, 0);
    title->setSpacing(12);
    m_ndNumber = new QLabel(m_ndHeader);
    m_ndNumber->setObjectName(QStringLiteral("ndNumber"));
    m_ndName = new ElidedLabel(m_ndHeader);
    m_ndName->setObjectName(QStringLiteral("ndName"));
    m_ndName->setMaxLines(2);
    m_ndName->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    title->addWidget(m_ndNumber, 0, Qt::AlignVCenter);
    title->addWidget(m_ndName, 1);
    hv->addLayout(title);
    outer->insertWidget(0, m_ndHeader);

    // ── Common fields: three rows instead of six ─────────────────────
    QFormLayout *form = m_headerForm;
    form->setContentsMargins(0, 14, 0, 0);
    auto caption = [this](const QString &text) {
        auto *l = new QLabel(text, m_inspectorBody);
        l->setObjectName(QStringLiteral("ndCaption"));
        return l;
    };
    auto rowOf = [] {
        auto *row = new QHBoxLayout();
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(8);
        return row;
    };

    takeFormRow(form, m_number);
    takeFormRow(form, m_name);
    auto *cueRow = rowOf();
    m_number->setFixedWidth(88);
    m_number->setToolTip(tr("Cue number"));
    m_name->setPlaceholderText(tr("Name"));
    cueRow->addWidget(m_number);
    cueRow->addWidget(m_name, 1);
    form->insertRow(0, tr("Cue"), cueRow);

    takeFormRow(form, m_preWait);
    takeFormRow(form, m_postWait);
    auto *waitRow = rowOf();
    m_preWait->setToolTip(tr("Pre-wait: how long after GO before this cue starts"));
    m_postWait->setToolTip(tr("Post-wait: how long before the next cue follows on"));
    waitRow->addWidget(caption(tr("PRE")));
    waitRow->addWidget(m_preWait, 1);
    waitRow->addSpacing(4);
    waitRow->addWidget(caption(tr("POST")));
    waitRow->addWidget(m_postWait, 1);
    form->insertRow(1, tr("Wait"), waitRow);

    takeFormRow(form, m_continueMode);
    takeFormRow(form, m_armedCheck);
    auto *continueRow = rowOf();
    continueRow->addWidget(m_continueMode, 1);
    continueRow->addWidget(m_armedCheck);
    form->insertRow(2, tr("Continue"), continueRow);

    // Notes last, in a section of their own, the full width of the panel.
    takeFormRow(form, m_notes);
    auto *notesBox = new QGroupBox(tr("Notes"), m_inspectorBody);
    auto *notesLayout = new QVBoxLayout(notesBox);
    m_notes->setMaximumHeight(110);
    notesLayout->addWidget(m_notes);
    outer->insertWidget(outer->count() - 1, notesBox);   // before the stretch

    // ── Shorter labels, so the one column fits them all ──────────────
    const QHash<QString, QString> shorter = {
        { tr("Linked DCA cue"), tr("DCA cue") },
        { tr("Step (sequential)"), tr("Step") },
        { tr("Target light cue"), tr("Light cue") },
        { tr("Target value"), tr("Fade to") },
        { tr("Arguments"), tr("Args") },
    };
    for (auto *f : findChildren<QFormLayout *>())
        for (int r = 0; r < f->rowCount(); ++r)
            if (auto *item = f->itemAt(r, QFormLayout::LabelRole))
                if (auto *label = qobject_cast<QLabel *>(item->widget())) {
                    label->setToolTip(label->text());
                    if (shorter.contains(label->text())) label->setText(shorter.value(label->text()));
                }

    // ── Sections: flat, capital heading, contents flush with the fields above ──
    for (auto *box : m_inspectorBody->findChildren<QGroupBox *>()) {
        const bool top = box->parentWidget() == m_inspectorBody;
        if (top) box->setTitle(box->title().toUpper());
        if (auto *l = box->layout()) l->setContentsMargins(0, 2, 0, 0);
    }

    // ── The file's name, large, above its path ───────────────────────
    auto fileLabel = [](QGroupBox *box) {
        auto *l = new ElidedLabel(box);
        l->setObjectName(QStringLiteral("ndFile"));
        l->setElideMode(Qt::ElideMiddle);
        if (auto *v = qobject_cast<QVBoxLayout *>(box->layout())) v->insertWidget(0, l);
        return l;
    };
    m_ndAudioFile = fileLabel(m_audioGroup);
    m_ndVisualFile = fileLabel(m_visualGroup);
    m_audioPath->setProperty("ndPath", true);
    m_visualPath->setProperty("ndPath", true);

    // Position / size: the spare width goes to the numbers, not to "x" and "y".
    for (QDoubleSpinBox *spin : { m_visualX, m_visualY, m_visualW, m_visualH })
        if (auto *row = qobject_cast<QBoxLayout *>(spin->parentWidget()->layout()))
            row->setStretchFactor(spin, 1);

    // ── The values you look for: larger and heavier ──────────────────
    for (QWidget *w : std::initializer_list<QWidget *>{
             m_number, m_name, m_preWait, m_postWait, m_waitDuration, m_targetCombo,
             m_fadeTarget, m_fadeValue, m_fadeDuration, m_lightFadeTarget, m_lightFadeDuration,
             m_audioFadeIn, m_audioFadeOut, m_audioTrimIn, m_audioTrimOut, m_vsGain,
             m_groupMode, m_oscAddress, m_midiBytes, m_textString })
        if (w) w->setProperty("ndKey", true);
    const auto &tk = Theme::tokens();
    m_audioGainLabel->setStyleSheet(QStringLiteral("color:%1; font-size:16px; font-weight:700;")
                                        .arg(tk.ink100.name()));
    m_audioPanLabel->setStyleSheet(QStringLiteral("color:%1; font-size:13px; font-weight:600;")
                                       .arg(tk.ink100.name()));

    setProperty("design", QStringLiteral("new"));
    setStyleSheet(styleSheetFor(tk));
    newDesignLabelColumn();
}

// One label column, the same width in every form, labels to the left so they
// start where the section heading starts. On a narrow panel the labels sit
// above their fields (Inspector::updateNarrowMode) and take what they need.
void Inspector::newDesignLabelColumn()
{
    for (auto *form : findChildren<QFormLayout *>()) {
        form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        form->setHorizontalSpacing(10);
        form->setVerticalSpacing(m_narrow ? 3 : 8);
        for (int r = 0; r < form->rowCount(); ++r) {
            auto *item = form->itemAt(r, QFormLayout::LabelRole);
            auto *label = item ? qobject_cast<QLabel *>(item->widget()) : nullptr;
            if (!label) continue;
            label->setObjectName(QStringLiteral("ndLabel"));
            if (m_narrow) {
                label->setMinimumWidth(0);
                label->setMaximumWidth(QWIDGETSIZE_MAX);
                label->setContentsMargins(0, 7, 0, 0);   // air above, so it reads with its field
            } else {
                label->setFixedWidth(kLabelColumn);
                label->setContentsMargins(0, 0, 0, 0);
            }
        }
    }
}

// What the header and the file names say, after every rebuild().
void Inspector::refreshNewDesign()
{
    if (!m_cue || !m_ndHeader) return;
    const auto &tk = Theme::tokens();

    m_ndBadge->setText(m_cue->typeName().toUpper());
    m_ndState->setVisible(!m_cue->isArmed());
    m_ndNumber->setText(shortNumber(m_cue->number()));
    auto say = [](ElidedLabel *label, const QString &text, const QString &whenEmpty) {
        const bool empty = text.isEmpty();
        label->setText(empty ? whenEmpty : text);
        if (label->property("unnamed").toBool() != empty) {
            label->setProperty("unnamed", empty);
            repolish(label);
        }
    };
    say(m_ndName, m_cue->name(), tr("Untitled"));

    // The cue's colour down the card's left edge (a quiet line when it has none).
    const QColor edge = m_cue->color().isValid() ? m_cue->color() : tk.outline;
    m_ndHeader->setStyleSheet(QStringLiteral(
        "QWidget#ndHeader { background:%1; border-left:4px solid %2; border-radius:4px; }")
        .arg(tk.bgRow.name(), edge.name()));

    if (auto *ac = qobject_cast<audio::AudioCue *>(m_cue.data()))
        say(m_ndAudioFile, QFileInfo(ac->filePath()).fileName(), tr("No file yet"));
    const bool hasFile = m_visualPath->isVisibleTo(m_visualGroup);
    m_ndVisualFile->setVisible(hasFile);
    if (hasFile) say(m_ndVisualFile, QFileInfo(m_visualPath->text()).fileName(), tr("No file yet"));
}

} // namespace quewi::ui
