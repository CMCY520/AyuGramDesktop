// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ui/boxes/advanced_search_box.h"

#include "apiwrap.h"
#include "ayu/ayu_settings.h"
#include "base/unixtime.h"
#include "base/weak_ptr.h"
#include "chat_helpers/compose/compose_show.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "data/data_types.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "main/session/session_show.h"
#include "mtproto/mtproto_response.h"
#include <rpl/producer.h>
#include <rpl/variable.h>
#include "settings/settings_common.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "ui/boxes/calendar_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/box_content.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/text/text.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include <QtCore/QDate>
#include <QtCore/QDateTime>
#include <QtCore/QPointer>
#include <QtCore/QTime>

#include <algorithm>
#include <memory>
#include <set>
#include <utility>
#include <vector>

namespace AyuAdvancedSearch {
namespace {

constexpr auto kPageSize = 50;
constexpr auto kMaxRestrictedCandidates = 24;
constexpr auto kSnippetLimit = 240;

enum class Scope {
	All = 0,
	Current = 1,
};

enum class Filter {
	All = 0,
	Photos = 1,
	Videos = 2,
	Files = 3,
	Music = 4,
	Voice = 5,
	Links = 6,
	Gif = 7,
};

struct ActiveQuery {
	Scope scope = Scope::All;
	Filter filter = Filter::All;
	QString query;
	int minDate = 0;
	int maxDate = 0;
	PeerId currentPeerId;
	bool includeRestricted = false;
};

struct SearchState {
	base::weak_ptr<Window::SessionController> weakController;
	QPointer<Ui::GenericBox> box;
	QPointer<Ui::InputField> queryField;
	QPointer<Ui::Checkbox> restrictedCheck;
	QPointer<Ui::VerticalLayout> results;
	QPointer<Ui::SlideWrap<Ui::SettingsButton>> loadMore;

	rpl::variable<QString> scopeText;
	rpl::variable<QString> filterText;
	rpl::variable<QString> fromText;
	rpl::variable<QString> toText;
	rpl::variable<QString> status;

	PeerId currentPeerId;
	Scope scope = Scope::All;
	Filter filter = Filter::All;
	QDate fromDate;
	QDate toDate;
	bool includeRestricted = true;
	ActiveQuery active;

	int generation = 0;
	int resultCount = 0;
	bool hasMore = false;
	bool loadingMore = false;
	bool restrictedActive = false;
	bool restrictedWasRun = false;
	std::set<FullMsgId> seen;
	std::vector<PeerId> restrictedQueue;
	size_t restrictedIndex = 0;
	int nextRate = 0;
	PeerId lastPeerId;
	MsgId lastId;
};

struct ParsedMessages {
	std::vector<FullMsgId> ids;
	int rawCount = 0;
	int count = 0;
	int nextRate = 0;
	bool hasNextRate = false;
	MsgId lastId;
	PeerId lastPeerId;
};

[[nodiscard]] int MinDateFor(const QDate &date) {
	return date.isValid()
		? int(base::unixtime::serialize(QDateTime(date, QTime(0, 0, 0))))
		: 0;
}

[[nodiscard]] int MaxDateFor(const QDate &date) {
	return date.isValid()
		? int(base::unixtime::serialize(QDateTime(date, QTime(23, 59, 59))))
		: 0;
}

[[nodiscard]] MTPMessagesFilter FilterToMTP(Filter filter) {
	switch (filter) {
	case Filter::Photos: return MTP_inputMessagesFilterPhotos();
	case Filter::Videos: return MTP_inputMessagesFilterVideo();
	case Filter::Files: return MTP_inputMessagesFilterDocument();
	case Filter::Music: return MTP_inputMessagesFilterMusic();
	case Filter::Voice: return MTP_inputMessagesFilterVoice();
	case Filter::Links: return MTP_inputMessagesFilterUrl();
	case Filter::Gif: return MTP_inputMessagesFilterGif();
	default: return MTP_inputMessagesFilterEmpty();
	}
}

[[nodiscard]] bool IsEligibleCandidate(PeerData *peer) {
	return peer && (peer->isChannel() || peer->isChat());
}

[[nodiscard]] std::vector<PeerId> CollectRestrictedCandidates(
		Main::Session *session,
		PeerId excluded) {
	auto result = std::vector<PeerId>();
	auto added = std::set<PeerId>();
	const auto add = [&](PeerData *peer) {
		if (!peer) {
			return;
		}
		if (result.size() >= kMaxRestrictedCandidates) {
			return;
		}
		if (peer->id == excluded || !IsEligibleCandidate(peer)) {
			return;
		}
		const auto &settings = AyuSettings::getInstance();
		const auto restricted = settings.isRestrictedSearchPeer(
				static_cast<int64>(peer->id.value))
			|| peer->hasSensitiveContent()
			|| peer->isScam()
			|| peer->isFake();
		if (restricted && added.insert(peer->id).second) {
			result.push_back(peer->id);
		}
	};
	const auto &persisted = AyuSettings::getInstance().restrictedSearchPeers();
	for (const auto rawId : persisted) {
		if (result.size() >= kMaxRestrictedCandidates) {
			break;
		}
		if (const auto peer = session->data().peerLoaded(
				PeerId(PeerIdHelper{ static_cast<uint64>(rawId) }))) {
			add(peer);
		}
	}
	if (result.size() < kMaxRestrictedCandidates) {
		for (const auto &row : session->data().chatsList()->indexed()->all()) {
			if (result.size() >= kMaxRestrictedCandidates) {
				break;
			}
			if (const auto history = row->history()) {
				add(history->peer.get());
			}
		}
	}
	return result;
}

[[nodiscard]] ParsedMessages ParseMessages(
		Main::Session *session,
		const MTPmessages_Messages &result) {
	auto parsed = ParsedMessages();
	const auto processMessages = [&](const MTPVector<MTPMessage> &messages) {
		for (const auto &message : messages.v) {
			++parsed.rawCount;
			const auto msgId = IdFromMessage(message);
			const auto peerId = PeerFromMessage(message);
			const auto date = DateFromMessage(message);
			if (const auto restricted = message.match(
					[&](const MTPDmessage &data) {
						return !Data::UnavailableReason::Extract(
							data.vrestriction_reason()).empty();
					},
					[](const auto &) {
						return false;
					})) {
				AyuSettings::getInstance().addRestrictedSearchPeer(
					static_cast<int64>(peerId.value));
			}
			if (const auto peer = session->data().peerLoaded(peerId)) {
				if (date) {
					const auto item = session->data().addNewMessage(
						message,
						MessageFlags(),
						NewMessageType::Existing);
					if (item) {
						parsed.ids.push_back(item->fullId());
					}
				}
				parsed.lastPeerId = peerId;
			}
			if (msgId) {
				parsed.lastId = msgId;
			}
		}
	};
	result.match(
		[&](const MTPDmessages_messages &data) {
			session->data().processUsers(data.vusers());
			session->data().processChats(data.vchats());
			processMessages(data.vmessages());
			parsed.count = int(data.vmessages().v.size());
		},
		[&](const MTPDmessages_messagesSlice &data) {
			session->data().processUsers(data.vusers());
			session->data().processChats(data.vchats());
			processMessages(data.vmessages());
			parsed.count = int(data.vcount().v);
			if (const auto nextRate = data.vnext_rate()) {
				parsed.nextRate = nextRate->v;
				parsed.hasNextRate = true;
			}
		},
		[&](const MTPDmessages_channelMessages &data) {
			session->data().processUsers(data.vusers());
			session->data().processChats(data.vchats());
			processMessages(data.vmessages());
			parsed.count = int(data.vcount().v);
		},
		[&](const MTPDmessages_messagesNotModified &) {
		});
	return parsed;
}

class ResultRow final : public Ui::RippleButton {
public:
	ResultRow(
		QWidget *parent,
		const QString &title,
		const QString &meta,
		const QString &snippet,
		Fn<void()> callback);

private:
	void paintEvent(QPaintEvent *e) override;
	int resizeGetHeight(int newWidth) override;

	Ui::Text::String _title;
	Ui::Text::String _meta;
	Ui::Text::String _snippet;
	bool _hasSnippet = false;
};

ResultRow::ResultRow(
	QWidget *parent,
	const QString &title,
	const QString &meta,
	const QString &snippet,
	Fn<void()> callback)
: RippleButton(parent, st::defaultRippleAnimationBgOver)
, _hasSnippet(!snippet.isEmpty()) {
	_title.setText(st::semiboldTextStyle, title);
	_meta.setText(st::defaultTextStyle, meta);
	if (_hasSnippet) {
		_snippet.setText(st::defaultTextStyle, snippet);
	}
	setPointerCursor(true);
	setClickedCallback(std::move(callback));
}

void ResultRow::paintEvent(QPaintEvent *e) {
	Painter p(this);
	if (isOver() || isDown()) {
		p.fillRect(rect(), st::windowBgOver);
	}
	paintRipple(p, 0, 0);

	const auto left = st::boxPadding.left();
	const auto right = st::boxPadding.right();
	const auto available = std::max(width() - left - right, 1);
	auto top = st::boxLittleSkip;

	p.setPen(st::windowFg);
	_title.drawLeftElided(p, left, top, available, width());
	top += st::semiboldFont->height + st::boxPadding.bottom();

	p.setPen(isOver() ? st::windowSubTextFgOver : st::windowSubTextFg);
	_meta.drawLeftElided(p, left, top, available, width());
	top += st::normalFont->height;

	if (_hasSnippet) {
		top += st::boxPadding.bottom();
		p.setPen(st::windowFg);
		_snippet.drawLeftElided(p, left, top, available, width());
	}
}

int ResultRow::resizeGetHeight(int newWidth) {
	auto result = st::boxLittleSkip
		+ st::semiboldFont->height
		+ st::boxPadding.bottom()
		+ st::normalFont->height;
	if (_hasSnippet) {
		result += st::boxPadding.bottom() + st::normalFont->height;
	}
	return result + st::boxLittleSkip;
}

[[nodiscard]] bool IsCurrent(
		const std::shared_ptr<SearchState> &state,
		int generation) {
	return state->box && (state->generation == generation);
}

void UpdateLoadMore(const std::shared_ptr<SearchState> &state) {
	if (const auto wrap = state->loadMore.data()) {
		wrap->toggle(state->hasMore, anim::type::instant);
		wrap->entity()->setDisabled(state->loadingMore);
	}
}

void UpdateStatus(const std::shared_ptr<SearchState> &state) {
	if (!state->box) {
		return;
	}
	if (state->restrictedActive) {
		state->status.force_assign(tr::ayu_AdvancedSearchSearching(tr::now));
		return;
	}
	if (!state->resultCount) {
		state->status.force_assign(tr::ayu_AdvancedSearchNoResults(tr::now));
		return;
	}
	auto text = tr::ayu_AdvancedSearchFound(tr::now)
		+ u" ("_q
		+ QString::number(state->resultCount)
		+ u")"_q;
	if (state->restrictedWasRun) {
		text += u" · "_q + tr::ayu_AdvancedSearchRestrictedDone(tr::now);
	}
	state->status.force_assign(std::move(text));
}

void AppendMessages(
		const std::shared_ptr<SearchState> &state,
		Main::Session *session,
		const std::vector<FullMsgId> &ids) {
	const auto results = state->results.data();
	if (!results) {
		return;
	}
	const auto weakController = state->weakController;
	const auto weakBox = QPointer<Ui::GenericBox>(state->box.data());
	for (const auto &fullId : ids) {
		if (!state->seen.insert(fullId).second) {
			continue;
		}
		const auto item = session->data().message(fullId);
		if (!item || item->isService()) {
			continue;
		}
		const auto peer = item->history()->peer.get();
		const auto from = item->displayFrom();
		const auto sender = from ? from->name() : item->author()->name();
		auto meta = sender;
		const auto dateText = langDateTime(base::unixtime::parse(item->date()));
		if (!meta.isEmpty()) {
			meta += u" · "_q;
		}
		meta += dateText;
		auto snippet = item->originalText().text.simplified();
		if (snippet.size() > kSnippetLimit) {
			snippet = snippet.left(kSnippetLimit) + u"…"_q;
		}
		results->add(
			object_ptr<ResultRow>(
				results,
				peer->name(),
				meta,
				snippet,
				[weakBox, weakController, fullId] {
					if (weakBox) {
						weakBox->closeBox();
					}
					if (const auto controller = weakController.get()) {
						controller->showPeerHistory(
							fullId.peer,
							Window::SectionShow::Way::Forward,
							fullId.msg);
					}
				}),
			QMargins(),
			style::al_justify);
		++state->resultCount;
	}
}

void RunNextRestricted(
	const std::shared_ptr<SearchState> &state,
	int generation,
	Main::Session *session,
	ActiveQuery active);

void RequestRestrictedPage(
		const std::shared_ptr<SearchState> &state,
		int generation,
		Main::Session *session,
		ActiveQuery active,
		PeerData *peer) {
	session->api().request(MTPmessages_Search(
		MTP_flags(0),
		peer->input(),
		MTP_string(active.query),
		MTP_inputPeerEmpty(), // from_id
		MTP_inputPeerEmpty(), // saved_peer_id
		MTPVector<MTPReaction>(), // saved_reaction
		MTP_int(0), // top_msg_id
		FilterToMTP(active.filter),
		MTP_int(active.minDate),
		MTP_int(active.maxDate),
		MTP_int(0), // offset_id
		MTP_int(0), // add_offset
		MTP_int(kPageSize),
		MTP_int(0), // max_id
		MTP_int(0), // min_id
		MTP_long(0) // hash
	)).done([=](const MTPmessages_Messages &result) {
		if (!IsCurrent(state, generation)) {
			return;
		}
		const auto parsed = ParseMessages(session, result);
		AppendMessages(state, session, parsed.ids);
		RunNextRestricted(state, generation, session, active);
		UpdateStatus(state);
	}).fail([=](const MTP::Error &error) {
		if (!IsCurrent(state, generation)) {
			return;
		}
		if (MTP::IsFloodError(error)) {
			state->restrictedIndex = state->restrictedQueue.size();
		}
		RunNextRestricted(state, generation, session, active);
		UpdateStatus(state);
	}).send();
}

void RunNextRestricted(
		const std::shared_ptr<SearchState> &state,
		int generation,
		Main::Session *session,
		ActiveQuery active) {
	if (!IsCurrent(state, generation)) {
		return;
	}
	while (state->restrictedIndex < state->restrictedQueue.size()) {
		const auto peerId = state->restrictedQueue[state->restrictedIndex++];
		const auto peer = session->data().peerLoaded(peerId);
		if (!peer || !IsEligibleCandidate(peer)) {
			continue;
		}
		RequestRestrictedPage(state, generation, session, active, peer);
		return;
	}
	state->restrictedActive = false;
	state->restrictedWasRun = true;
	UpdateStatus(state);
}

void BeginRestricted(
		const std::shared_ptr<SearchState> &state,
		int generation,
		Main::Session *session,
		ActiveQuery active) {
	if (!IsCurrent(state, generation)) {
		return;
	}
	if (!active.includeRestricted || active.scope != Scope::All) {
		state->restrictedActive = false;
		UpdateStatus(state);
		return;
	}
	auto candidates = CollectRestrictedCandidates(
		session,
		active.currentPeerId);
	if (candidates.empty()) {
		state->restrictedActive = false;
		UpdateStatus(state);
		return;
	}
	state->restrictedQueue = std::move(candidates);
	state->restrictedIndex = 0;
	state->restrictedActive = true;
	UpdateStatus(state);
	RunNextRestricted(state, generation, session, std::move(active));
}

void RequestGlobalPage(
		const std::shared_ptr<SearchState> &state,
		int generation,
		Main::Session *session,
		ActiveQuery active,
		bool initial) {
	const auto offsetRate = initial ? 0 : state->nextRate;
	const auto offsetId = initial ? MsgId() : state->lastId;
	const auto lastPeer = (!initial && state->lastPeerId)
		? session->data().peerLoaded(state->lastPeerId)
		: nullptr;
	using Flag = MTPmessages_SearchGlobal::Flag;
	state->loadingMore = !initial;
	session->api().request(MTPmessages_SearchGlobal(
		MTP_flags(Flag::f_folder_id),
		MTP_int(0), // folder_id: main list only
		MTPInputChannel(), // community
		MTP_string(active.query),
		FilterToMTP(active.filter),
		MTP_int(active.minDate),
		MTP_int(active.maxDate),
		MTP_int(offsetRate),
		lastPeer ? lastPeer->input() : MTP_inputPeerEmpty(),
		MTP_int(offsetId),
		MTP_int(kPageSize)
	)).done([=](const MTPmessages_Messages &result) {
		if (!IsCurrent(state, generation)) {
			return;
		}
		const auto parsed = ParseMessages(session, result);
		AppendMessages(state, session, parsed.ids);
		state->loadingMore = false;
		const auto rateUpdated = parsed.hasNextRate
			&& parsed.nextRate
			&& (parsed.nextRate != offsetRate);
		if (rateUpdated) {
			state->nextRate = parsed.nextRate;
		}
		if (parsed.lastPeerId) {
			state->lastPeerId = parsed.lastPeerId;
		}
		if (parsed.lastId) {
			state->lastId = parsed.lastId;
		}
		state->hasMore = rateUpdated && (parsed.rawCount > 0);
		UpdateLoadMore(state);
		if (initial) {
			BeginRestricted(state, generation, session, std::move(active));
		} else {
			UpdateStatus(state);
		}
	}).fail([=](const MTP::Error &error) {
		if (!IsCurrent(state, generation)) {
			return;
		}
		state->loadingMore = false;
		if (initial) {
			state->hasMore = false;
			UpdateLoadMore(state);
			if (error.type() == u"SEARCH_QUERY_EMPTY"_q) {
				UpdateStatus(state);
			} else {
				state->status.force_assign(
					tr::ayu_AdvancedSearchError(tr::now)
					+ u": "_q
					+ error.type());
			}
		} else {
			UpdateLoadMore(state);
			state->status.force_assign(
				tr::ayu_AdvancedSearchError(tr::now)
				+ u": "_q
				+ error.type());
		}
	}).send();
}

void RequestPeerPage(
		const std::shared_ptr<SearchState> &state,
		int generation,
		Main::Session *session,
		ActiveQuery active,
		bool initial) {
	const auto peer = session->data().peerLoaded(active.currentPeerId);
	if (!peer) {
		state->loadingMore = false;
		state->hasMore = false;
		UpdateLoadMore(state);
		state->status.force_assign(
			tr::ayu_AdvancedSearchCurrentUnavailable(tr::now));
		return;
	}
	const auto offsetId = initial ? MsgId() : state->lastId;
	state->loadingMore = !initial;
	session->api().request(MTPmessages_Search(
		MTP_flags(0),
		peer->input(),
		MTP_string(active.query),
		MTP_inputPeerEmpty(), // from_id
		MTP_inputPeerEmpty(), // saved_peer_id
		MTPVector<MTPReaction>(), // saved_reaction
		MTP_int(0), // top_msg_id
		FilterToMTP(active.filter),
		MTP_int(active.minDate),
		MTP_int(active.maxDate),
		MTP_int(offsetId),
		MTP_int(0), // add_offset
		MTP_int(kPageSize),
		MTP_int(0), // max_id
		MTP_int(0), // min_id
		MTP_long(0) // hash
	)).done([=](const MTPmessages_Messages &result) {
		if (!IsCurrent(state, generation)) {
			return;
		}
		const auto parsed = ParseMessages(session, result);
		AppendMessages(state, session, parsed.ids);
		state->loadingMore = false;
		if (parsed.lastId) {
			state->lastId = parsed.lastId;
		}
		state->hasMore = (parsed.rawCount >= kPageSize) && (parsed.lastId != MsgId());
		UpdateLoadMore(state);
		UpdateStatus(state);
	}).fail([=](const MTP::Error &error) {
		if (!IsCurrent(state, generation)) {
			return;
		}
		state->loadingMore = false;
		if (error.type() == u"SEARCH_QUERY_EMPTY"_q) {
			state->hasMore = false;
			UpdateLoadMore(state);
			UpdateStatus(state);
		} else if (initial) {
			state->hasMore = false;
			UpdateLoadMore(state);
			state->status.force_assign(
				tr::ayu_AdvancedSearchError(tr::now)
				+ u": "_q
				+ error.type());
		} else {
			UpdateLoadMore(state);
			state->status.force_assign(
				tr::ayu_AdvancedSearchError(tr::now)
				+ u": "_q
				+ error.type());
		}
	}).send();
}

void LoadMore(const std::shared_ptr<SearchState> &state) {
	if (!state->box || state->loadingMore || !state->hasMore) {
		return;
	}
	const auto controller = state->weakController.get();
	if (!controller) {
		return;
	}
	const auto generation = state->generation;
	state->loadingMore = true;
	UpdateLoadMore(state);
	const auto session = &controller->session();
	if (state->active.scope == Scope::Current) {
		RequestPeerPage(
			state,
			generation,
			session,
			state->active,
			false);
	} else {
		RequestGlobalPage(
			state,
			generation,
			session,
			state->active,
			false);
	}
}

void StartSearch(const std::shared_ptr<SearchState> &state) {
	if (!state->box) {
		return;
	}
	const auto controller = state->weakController.get();
	if (!controller) {
		return;
	}
	const auto session = &controller->session();
	const auto query = state->queryField
		? state->queryField->getLastText().trimmed()
		: QString();
	const auto includeRestricted = state->restrictedCheck
		? state->restrictedCheck->checked()
		: state->includeRestricted;
	state->includeRestricted = includeRestricted;
	const auto generation = ++state->generation;

	state->loadingMore = false;
	state->hasMore = false;
	state->nextRate = 0;
	state->lastPeerId = PeerId();
	state->lastId = MsgId();
	state->restrictedActive = false;
	state->restrictedWasRun = false;
	state->restrictedQueue.clear();
	state->restrictedIndex = 0;
	state->active = ActiveQuery();
	if (state->results) {
		state->results->clear();
	}
	state->seen.clear();
	state->resultCount = 0;
	UpdateLoadMore(state);

	if (query.isEmpty() && state->filter == Filter::All) {
		state->status.force_assign(
			tr::ayu_AdvancedSearchNoQuery(tr::now));
		return;
	}
	if (state->fromDate.isValid()
		&& state->toDate.isValid()
		&& state->fromDate > state->toDate) {
		state->status.force_assign(
			tr::ayu_AdvancedSearchDateRangeInvalid(tr::now));
		return;
	}

	state->active.scope = state->scope;
	state->active.filter = state->filter;
	state->active.query = query;
	state->active.minDate = MinDateFor(state->fromDate);
	state->active.maxDate = MaxDateFor(state->toDate);
	state->active.currentPeerId = state->currentPeerId;
	state->active.includeRestricted = includeRestricted;

	state->status.force_assign(tr::ayu_AdvancedSearchSearching(tr::now));
	if (state->active.scope == Scope::Current) {
		if (state->currentPeerId) {
			RequestPeerPage(
				state,
				generation,
				session,
				state->active,
				true);
		} else {
			state->status.force_assign(
				tr::ayu_AdvancedSearchCurrentUnavailable(tr::now));
		}
	} else {
		RequestGlobalPage(
			state,
			generation,
			session,
			state->active,
			true);
	}
}

void ResetSearch(const std::shared_ptr<SearchState> &state) {
	if (!state->box) {
		return;
	}
	++state->generation;
	state->scope = Scope::All;
	state->filter = Filter::All;
	state->fromDate = QDate();
	state->toDate = QDate();
	state->includeRestricted = true;
	if (state->queryField) {
		state->queryField->setText(QString());
	}
	if (state->restrictedCheck) {
		state->restrictedCheck->setChecked(
			true,
			Ui::Checkbox::NotifyAboutChange::DontNotify);
	}
	state->scopeText.force_assign(
		tr::ayu_AdvancedSearchScopeAll(tr::now));
	state->filterText.force_assign(
		tr::ayu_AdvancedSearchFilterAll(tr::now));
	state->fromText.force_assign(
		tr::ayu_AdvancedSearchAnyDate(tr::now));
	state->toText.force_assign(
		tr::ayu_AdvancedSearchAnyDate(tr::now));
	state->status.force_assign(QString());
	if (state->results) {
		state->results->clear();
	}
	state->seen.clear();
	state->resultCount = 0;
	state->active = ActiveQuery();
	state->loadingMore = false;
	state->hasMore = false;
	state->nextRate = 0;
	state->lastPeerId = PeerId();
	state->lastId = MsgId();
	state->restrictedActive = false;
	state->restrictedWasRun = false;
	state->restrictedQueue.clear();
	state->restrictedIndex = 0;
	UpdateLoadMore(state);
}

void ChooseOption(
		const std::shared_ptr<SearchState> &state,
		bool scopeChoice) {
	if (!state->box) {
		return;
	}
	const auto controller = state->weakController.get();
	if (!controller) {
		return;
	}
	const auto options = scopeChoice
		? std::vector<QString>{
			tr::ayu_AdvancedSearchScopeAll(tr::now),
			tr::ayu_AdvancedSearchScopeCurrent(tr::now),
		}
		: std::vector<QString>{
			tr::ayu_AdvancedSearchFilterAll(tr::now),
			tr::ayu_AdvancedSearchFilterPhotos(tr::now),
			tr::ayu_AdvancedSearchFilterVideos(tr::now),
			tr::ayu_AdvancedSearchFilterFiles(tr::now),
			tr::ayu_AdvancedSearchFilterMusic(tr::now),
			tr::ayu_AdvancedSearchFilterVoice(tr::now),
			tr::ayu_AdvancedSearchFilterLinks(tr::now),
			tr::ayu_AdvancedSearchFilterGif(tr::now),
		};
	const auto initial = scopeChoice
		? int(state->scope)
		: int(state->filter);
	controller->show(Box([=](not_null<Ui::GenericBox*> choice) {
		SingleChoiceBox(choice, SingleChoiceBoxArgs{
			.title = scopeChoice
				? tr::ayu_AdvancedSearchScope()
				: tr::ayu_AdvancedSearchFilter(),
			.options = options,
			.initialSelection = initial,
			.callback = [=](int index) {
				if (!state->box) {
					return;
				}
				if (scopeChoice) {
					state->scope = (index == 1) ? Scope::Current : Scope::All;
					state->scopeText.force_assign(
						options[(index == 1) ? 1 : 0]);
				} else {
					const auto valid = (index >= 0)
						&& (index < int(options.size()));
					state->filter = valid
						? static_cast<Filter>(index)
						: Filter::All;
					state->filterText.force_assign(
						options[valid ? index : 0]);
				}
			},
		});
	}));
}

void ChooseDate(
		const std::shared_ptr<SearchState> &state,
		bool from) {
	if (!state->box) {
		return;
	}
	const auto controller = state->weakController.get();
	if (!controller) {
		return;
	}
	const auto today = QDate::currentDate();
	const auto selected = from ? state->fromDate : state->toDate;
	const auto highlighted = selected.isValid() ? selected : today;
	controller->uiShow()->show(Box<Ui::CalendarBox>(Ui::CalendarBoxArgs{
		.month = highlighted,
		.highlighted = highlighted,
		.callback = [state, from](QDate chosen, Fn<void()> close) {
			close();
			if (!state->box) {
				return;
			}
			const auto text = chosen.toString(Qt::ISODate);
			if (from) {
				state->fromDate = chosen;
				state->fromText.force_assign(text);
			} else {
				state->toDate = chosen;
				state->toText.force_assign(text);
			}
		},
		.minDate = QDate(2013, 8, 1),
		.maxDate = today,
	}));
}

} // namespace

void Show(Window::SessionController *controller) {
	if (!controller) {
		return;
	}
	const auto state = std::make_shared<SearchState>();
	state->weakController = base::make_weak(controller);
	if (const auto peer = controller->activeChatCurrent().peer()) {
		state->currentPeerId = peer->id;
	}
	state->scopeText.force_assign(
		tr::ayu_AdvancedSearchScopeAll(tr::now));
	state->filterText.force_assign(
		tr::ayu_AdvancedSearchFilterAll(tr::now));
	state->fromText.force_assign(
		tr::ayu_AdvancedSearchAnyDate(tr::now));
	state->toText.force_assign(
		tr::ayu_AdvancedSearchAnyDate(tr::now));

	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		state->box = box.get();
		box->setTitle(tr::ayu_AdvancedSearch());
		box->setWidth(st::boxWideWidth);
		box->setMaxHeight(st::boxMaxListHeight);
		box->addTopButton(st::boxTitleClose, [=] {
			box->closeBox();
		});

		const auto layout = box->verticalLayout();
		const auto query = box->addRow(
			object_ptr<Ui::InputField>(
				box.get(),
				st::defaultInputField,
				Ui::InputField::Mode::SingleLine,
				tr::ayu_AdvancedSearchQuery(),
				QString()),
			st::boxRowPadding,
			style::al_justify);
		state->queryField = query;
		box->setFocusCallback([=] {
			query->setFocusFast();
		});
		query->submits() | rpl::on_next(
			[=](Qt::KeyboardModifiers) {
				StartSearch(state);
			},
			query->lifetime());

		box->addSkip(st::boxLittleSkip);
		Settings::AddButtonWithLabel(
			layout,
			tr::ayu_AdvancedSearchScope(),
			state->scopeText.value(),
			st::settingsButtonNoIcon
		)->addClickHandler([=] {
			ChooseOption(state, true);
		});
		Settings::AddButtonWithLabel(
			layout,
			tr::ayu_AdvancedSearchFilter(),
			state->filterText.value(),
			st::settingsButtonNoIcon
		)->addClickHandler([=] {
			ChooseOption(state, false);
		});
		Settings::AddButtonWithLabel(
			layout,
			tr::ayu_AdvancedSearchFrom(),
			state->fromText.value(),
			st::settingsButtonNoIcon
		)->addClickHandler([=] {
			ChooseDate(state, true);
		});
		Settings::AddButtonWithLabel(
			layout,
			tr::ayu_AdvancedSearchTo(),
			state->toText.value(),
			st::settingsButtonNoIcon
		)->addClickHandler([=] {
			ChooseDate(state, false);
		});

		layout->add(
			object_ptr<Ui::LinkButton>(
				layout.get(),
				tr::ayu_AdvancedSearchReset(tr::now),
				st::boxLinkButton),
			QMargins(
				st::boxPadding.left(),
				st::boxLittleSkip,
				st::boxPadding.right(),
				st::boxLittleSkip),
			style::al_center)->setClickedCallback([=] {
				ResetSearch(state);
			});

		const auto restricted = layout->add(
			object_ptr<Ui::Checkbox>(
				layout.get(),
				tr::ayu_AdvancedSearchRestricted(tr::now),
				true,
				st::defaultBoxCheckbox),
			st::boxRowPadding,
			style::al_justify);
		state->restrictedCheck = restricted;

		layout->add(
			object_ptr<Ui::FlatLabel>(
				layout.get(),
				tr::ayu_AdvancedSearchRestrictedAbout(),
				st::boxDividerLabel),
			st::defaultBoxDividerLabelPadding,
			style::al_justify);

		layout->add(
			object_ptr<Ui::FlatLabel>(
				layout.get(),
				state->status.value(),
				st::boxDividerLabel),
			st::defaultBoxDividerLabelPadding,
			style::al_justify);

		const auto results = layout->add(
			object_ptr<Ui::VerticalLayout>(layout.get()),
			style::margins(),
			style::al_justify);
		state->results = results;

		const auto loadMore = layout->add(
			object_ptr<Ui::SlideWrap<Ui::SettingsButton>>(
				layout.get(),
				object_ptr<Ui::SettingsButton>(
					layout.get(),
					tr::ayu_AdvancedSearchLoadMore(),
					st::settingsButtonNoIcon)),
			style::margins(),
			style::al_justify);
		loadMore->hide(anim::type::instant);
		loadMore->entity()->setClickedCallback([=] {
			LoadMore(state);
		});
		state->loadMore = loadMore;

		box->addButton(
			tr::ayu_AdvancedSearchSearch(),
			[=] {
				StartSearch(state);
			});
	}));
}

} // namespace AyuAdvancedSearch
