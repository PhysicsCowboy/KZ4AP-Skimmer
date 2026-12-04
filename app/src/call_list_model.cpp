#include "call_list_model.hpp"

#include <QFontDatabase>

#include <algorithm>
#include <cmath>
#include <utility>

namespace kz4ap::app {

CallListModel::CallListModel(QObject* parent)
    : QAbstractTableModel(parent), search_(std::make_unique<callsign::CallSearch>()), fixed_font_(QFontDatabase::systemFont(QFontDatabase::FixedFont)) {}

void CallListModel::start(std::shared_ptr<const callsign::KnownCalls> known, std::optional<double> center_hz) {
    beginResetModel();
    known_ = std::move(known);
    callsign::CallSearchConfig config;
    callsign::apply_strictness(config, strictness_);
    search_ = std::make_unique<callsign::CallSearch>(config, known_);
    seen_version_ = search_->version();
    shown_.clear();
    shown_bases_.clear();
    center_hz_ = center_hz;
    now_s_ = 0;
    endResetModel();
    emit headerDataChanged(Qt::Horizontal, kFrequency, kFrequency);
}

void CallListModel::stop() {
    beginResetModel();
    search_.reset();
    shown_.clear();
    shown_bases_.clear();
    endResetModel();
}

void CallListModel::set_known(std::shared_ptr<const callsign::KnownCalls> known) {
    known_ = std::move(known);
    if (search_) search_->set_known(known_);
}

void CallListModel::set_strictness(double points) {
    strictness_ = callsign::sanitized_strictness(points);
    if (search_) search_->set_strictness(strictness_);
}

void CallListModel::set_signed_only(bool on) {
    if (on == signed_only_) return;
    signed_only_ = on;
    reset_rows();
}

std::vector<std::size_t> CallListModel::pick() const {
    std::vector<std::size_t> out;
    if (!search_) return out;
    const std::vector<callsign::CallRow>& rows = search_->calls();
    out.reserve(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (!signed_only_ || callsign::is_signed(rows[i])) out.push_back(i);
    return out;
}

void CallListModel::reset_rows() {
    beginResetModel();
    if (search_) seen_version_ = search_->version();
    shown_ = pick();
    shown_bases_.clear();
    for (const std::size_t i : shown_) shown_bases_.push_back(search_->calls()[i].base);
    endResetModel();
}

std::vector<callsign::CallRow> CallListModel::shown_rows() const {
    std::vector<callsign::CallRow> out;
    if (!search_) return out;
    for (const std::size_t i : pick()) out.push_back(search_->calls()[i]);
    return out;
}

std::optional<std::string> CallListModel::base_at(int row) const {
    if (row < 0 || static_cast<std::size_t>(row) >= shown_bases_.size()) return std::nullopt;
    return shown_bases_[static_cast<std::size_t>(row)];
}

std::optional<double> CallListModel::freq_of(const std::string& base) const {
    if (!search_) return std::nullopt;
    for (const callsign::CallRow& r : search_->calls())
        if (r.base == base) return r.freq_hz;
    return std::nullopt;
}

void CallListModel::refresh(double now_s) {
    now_s_ = now_s;
    if (!search_) return;
    // A row can start to show without the stage adding one: a call that signs for the first time, with signed calls only.
    if (search_->version() != seen_version_ || (signed_only_ && pick() != shown_)) {
        reset_rows();
        shown_second_ = std::floor(now_s);
    } else if (rowCount() > 0 && std::floor(now_s) != shown_second_) {
        // The times since a call was heard read in whole seconds, and the counts go with them.
        shown_second_ = std::floor(now_s);
        emit dataChanged(index(0, 0), index(rowCount() - 1, kColumnCount - 1));
    }
}

int CallListModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : static_cast<int>(shown_.size()); }

int CallListModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : kColumnCount; }

QVariant CallListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= rowCount() || !search_) return {};
    const std::size_t at = shown_[static_cast<std::size_t>(index.row())];
    if (at >= search_->calls().size()) return {};
    const callsign::CallRow& row = search_->calls()[at];
    if (role == Qt::UserRole) {  // what to sort by
        switch (index.column()) {
            case kCall: return QString::fromStdString(row.call);
            case kFrequency: return row.freq_hz;
            case kLastHeard: return -row.last_s;
            case kCount: return row.count;
            default: return callsign::is_signed(row) ? 0 : (row.heard ? 1 : 2);
        }
    }
    if (role == Qt::DisplayRole) {
        switch (index.column()) {
            case kCall: return QString::fromStdString(row.call);
            case kFrequency:
                return center_hz_ ? QString::asprintf("%.2f", (*center_hz_ + row.freq_hz) / 1000.0) : QString::asprintf("%+.2f", row.freq_hz / 1000.0);
            case kLastHeard: {
                const int ago = static_cast<int>(std::max(0.0, now_s_ - row.last_s));
                return ago < 60 ? tr("%1 s").arg(ago) : tr("%1 min").arg(ago / 60);
            }
            case kCount: return row.count;
            case kHow:
                if (callsign::is_signed(row)) return tr("signed");
                return row.heard ? tr("bare") : tr("named");
            default: return {};
        }
    }
    if (role == Qt::ToolTipRole && index.column() == kHow)
        return tr("signed: sent at least once after DE, CQ or TEST, or before K, KN or AR. bare: the call alone, or sent twice. named: only by "
                  "another station (before DE or 5NN), so the frequency is that station's.");
    if (role == Qt::TextAlignmentRole && index.column() != kCall && index.column() != kHow)
        return QVariant::fromValue(Qt::AlignRight | Qt::AlignVCenter);
    if (role == Qt::FontRole && index.column() == kCall) return fixed_font_;
    return {};
}

QVariant CallListModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    switch (section) {
        case kCall: return tr("Call");
        case kFrequency: return center_hz_ ? tr("Frequency\n(kHz)") : tr("Frequency\n(kHz from center)");
        case kLastHeard: return tr("Last heard\n(ago)");
        case kCount: return tr("Count\n(readings)");
        case kHow: return tr("How");
        default: return {};
    }
}

}  // namespace kz4ap::app
