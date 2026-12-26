#include "calls/TileControls.h"
#include "calls/Participants.h"
#include <QModelIndex>

namespace {
    namespace call = driscord::call;
    using Sound = call::TileControls::Sound;
    using Watch = call::TileControls::Watch;

    bool offers(const std::optional<call::TileControls>& controls, Watch watch) {
        return controls && controls->watch == watch;
    }

    bool offers(const std::optional<call::TileControls>& controls, Sound sound) {
        return controls && controls->sound == sound;
    }
} // namespace

TileControls::TileControls(QObject* parent)
    : QObject(parent) {}

void TileControls::setParticipants(Participants* participants) {
    if (m_participants == participants)
        return;
    if (m_participants)
        disconnect(m_participants, nullptr, this, nullptr);
    m_participants = participants;
    if (participants) {
        connect(participants, &QAbstractItemModel::dataChanged, this, &TileControls::onDataChanged);
        connect(participants, &QAbstractItemModel::rowsInserted, this, &TileControls::refresh);
        connect(participants, &QAbstractItemModel::rowsRemoved, this, &TileControls::refresh);
        connect(participants, &QAbstractItemModel::modelReset, this, &TileControls::refresh);
    }
    emit targetChanged();
    refresh();
}

void TileControls::setKind(QmlTileKind::Value kind) {
    if (m_kind == kind)
        return;
    m_kind = kind;
    emit targetChanged();
    refresh();
}

void TileControls::setKey(const QString& key) {
    if (m_key == key)
        return;
    m_key = key;
    emit targetChanged();
    refresh();
}

bool TileControls::watch() const { return offers(m_controls, Watch::Offer); }

bool TileControls::leaveStream() const { return offers(m_controls, Watch::Leave); }

bool TileControls::volume() const { return offers(m_controls, Sound::Voice) || offers(m_controls, Sound::Stream); }

bool TileControls::ownVoice() const { return offers(m_controls, Sound::Own); }

void TileControls::onDataChanged(const QModelIndex& from, const QModelIndex& to, const QList<int>& roles) {
    if (m_key.isEmpty())
        return;
    if (!roles.isEmpty() && !roles.contains(Participants::KeyRole) && !roles.contains(Participants::IsYouRole) &&
        !roles.contains(Participants::StreamingRole) && !roles.contains(Participants::WatchingRole))
        return;
    const int row = m_participants ? m_participants->indexOf(m_key) : -1;
    if (row >= 0 && (row < from.row() || row > to.row()))
        return;
    refresh();
}

void TileControls::refresh() {
    std::optional<call::TileControls> controls;
    if (const auto participant = m_participants ? m_participants->participant(m_key) : std::nullopt)
        controls = call::tile_controls(QmlTileKind::toCore(m_kind), *participant);
    if (controls == m_controls)
        return;
    const bool wasPresent = present();
    m_controls = controls;
    emit changed();
    if (wasPresent && !present())
        emit gone();
}

Participants* TileControls::participants() const { return m_participants; }

QmlTileKind::Value TileControls::kind() const { return m_kind; }

QString TileControls::key() const { return m_key; }

bool TileControls::present() const { return m_controls.has_value(); }

bool TileControls::streamStats() const { return m_controls && m_controls->stream_stats; }

bool TileControls::stopSharing() const { return m_controls && m_controls->stop_sharing; }
