// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/ui/settings/settings_general.h"

#include "lang_auto.h"
#include "ayu/ayu_settings.h"
#include "ayu/ui/boxes/edit_mark_box.h"
#include "ayu/ui/settings/ayu_builder.h"
#include "ayu/ui/settings/settings_ayu_utils.h"
#include "ayu/ui/settings/settings_main.h"
#include "base/platform/base_platform_info.h"
#include "base/weak_ptr.h"
#include "core/application.h"
#include "lang/lang_text_entity.h"
#include "platform/platform_translate_provider.h"
#include "settings/settings_builder.h"
#include "settings/settings_common.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/toast/toast.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonParseError>
#include <QtCore/QJsonValue>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <utility>
#include <vector>

namespace Settings {

using namespace Builder;
using namespace AyuBuilder;

namespace {

constexpr auto kTranslationDefaultBaseUrl = "https://index-translate.bilibili.com/v1";
constexpr auto kModelsRequestTimeoutMs = 15000;

QString NormalizeTranslationBaseUrl(QString base) {
	base = base.trimmed();
	if (base.isEmpty()) {
		base = QString::fromLatin1(kTranslationDefaultBaseUrl);
	}
	while (base.endsWith(QLatin1Char('/'))) {
		base.chop(1);
	}
	const auto chatSuffix = QStringLiteral("/chat/completions");
	if (base.endsWith(chatSuffix)) {
		base.chop(chatSuffix.size());
	}
	return base;
}

std::vector<QString> ParseTranslationModels(const QByteArray &body) {
	auto result = std::vector<QString>();
	const auto add = [&](const QJsonValue &value) {
		auto id = QString();
		if (value.isString()) {
			id = value.toString().trimmed();
		} else if (value.isObject()) {
			const auto object = value.toObject();
			id = object.value(QStringLiteral("id")).toString().trimmed();
			if (id.isEmpty()) {
				id = object.value(QStringLiteral("name")).toString().trimmed();
			}
		}
		if (!id.isEmpty()) {
			result.push_back(std::move(id));
		}
	};
	const auto addArray = [&](const QJsonArray &array) {
		for (const auto &item : array) {
			add(item);
		}
	};
	auto error = QJsonParseError();
	const auto document = QJsonDocument::fromJson(body, &error);
	if (error.error != QJsonParseError::NoError) {
		return result;
	}
	if (document.isArray()) {
		addArray(document.array());
	} else if (document.isObject()) {
		const auto root = document.object();
		addArray(root.value(QStringLiteral("data")).toArray());
		addArray(root.value(QStringLiteral("models")).toArray());
	}
	std::sort(result.begin(), result.end());
	result.erase(std::unique(result.begin(), result.end()), result.end());
	return result;
}

void ShowTranslationModelPicker(not_null<Window::SessionController*> controller) {
	const auto weak = base::make_weak(controller);
	const auto base = NormalizeTranslationBaseUrl(
		AyuSettings::getInstance().translationCustomUrl());

	const auto loading = controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::ayu_TranslationChooseModel());
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::ayu_TranslationModelsFetching(),
			st::boxDividerLabel));
	}));

	auto manager = new QNetworkAccessManager();
	auto request = QNetworkRequest(QUrl(base + QStringLiteral("/models")));
	request.setRawHeader(QByteArrayLiteral("Accept"), QByteArrayLiteral("application/json"));
	request.setRawHeader(QByteArrayLiteral("User-Agent"), QByteArrayLiteral("AyuGramDesktop"));
	request.setAttribute(
		QNetworkRequest::RedirectPolicyAttribute,
		QNetworkRequest::NoLessSafeRedirectPolicy);
	const auto reply = manager->get(request);
	auto timer = new QTimer(reply);
	timer->setSingleShot(true);
	timer->setInterval(kModelsRequestTimeoutMs);
	QObject::connect(timer, &QTimer::timeout, reply, [reply] {
		if (reply && reply->isRunning()) {
			reply->abort();
		}
	});
	timer->start();

	QObject::connect(reply, &QNetworkReply::finished, reply, [=] {
		timer->stop();
		const auto error = reply->error();
		const auto body = reply->readAll();
		manager->deleteLater();

		const auto strong = weak.get();
		const auto loadingBox = loading.get();
		if (!strong || !loadingBox) {
			return;
		}
		const auto models = (error == QNetworkReply::NoError)
			? ParseTranslationModels(body)
			: std::vector<QString>();
		if (models.empty()) {
			loadingBox->closeBox();
			strong->showToast(error == QNetworkReply::NoError
				? tr::ayu_TranslationModelsEmpty(tr::now)
				: tr::ayu_TranslationModelsFailed(tr::now));
			return;
		}
		const auto current = AyuSettings::getInstance()
			.translationCustomModel()
			.trimmed();
		auto initial = 0;
		for (auto i = 0; i != int(models.size()); ++i) {
			if (models[i] == current) {
				initial = i;
				break;
			}
		}
		strong->show(Box([=](not_null<Ui::GenericBox*> box) {
			SingleChoiceBox(box, {
				.title = tr::ayu_TranslationChooseModel(),
				.options = models,
				.initialSelection = initial,
				.callback = [=](int index) {
					if (index >= 0 && index < int(models.size())) {
						AyuSettings::getInstance().setTranslationCustomModel(
							models[index]);
					}
				},
			});
		}), Ui::LayerOption::CloseOther);
	});
}

void BuildTranslator(SectionBuilder &builder, AyuSectionBuilder &ayu) {
	builder.addSubsectionTitle(tr::lng_translate_settings_subtitle());

	auto *settings = &AyuSettings::getInstance();

	const auto options = std::vector{
		std::pair(TranslationProvider::IndexTranslate, QString("自定义 (OpenAI 兼容)")),
		std::pair(TranslationProvider::Google, QString("Google")),
	};
	const auto nativeAvailable = Platform::IsTranslateProviderAvailable();
	auto availableOptions = options;
	if (nativeAvailable) {
		availableOptions.push_back(std::pair(
			TranslationProvider::Native,
			[] {
				if constexpr (Platform::IsMac()) {
					return QString("macOS");
				} else if constexpr (Platform::IsWindows()) {
					return QString("Windows");
				} else {
					return QString("Linux");
				}
			}()));
	}
	auto optionLabels = std::vector<QString>();
	optionLabels.reserve(availableOptions.size());
	for (const auto &option : availableOptions) {
		optionLabels.push_back(option.second);
	}

	const auto getIndex = [=](TranslationProvider val) {
		const auto i = ranges::find(
			availableOptions,
			val,
			&std::pair<TranslationProvider, QString>::first);
		return (i != end(availableOptions))
			? int(i - begin(availableOptions))
			: 0;
	};

	auto currentVal = AyuSettings::getInstance().translationProviderValue()
		| rpl::map(getIndex)
		| rpl::map([=](int val) { return availableOptions[val].second; });

	const auto button = builder.addButton({
		.id = u"ayu/translationProvider"_q,
		.title = tr::ayu_TranslationProvider(),
		.st = &st::settingsButtonNoIcon,
		.label = std::move(currentVal),
		.onClick = [=] {
			if (const auto controller = Core::App().activeWindow()->sessionController()) {
				controller->show(Box(
						[=](not_null<Ui::GenericBox*> box) {
							const auto save = [=](int index) {
								const auto option = availableOptions[index].first;
								AyuSettings::getInstance().setTranslationProvider(option);

								if constexpr (Platform::IsMac()) {
									if (option == TranslationProvider::Native) {
										controller->showToast(Ui::Toast::Config{
											.text = tr::lng_translate_settings_use_platform_mac_about(tr::now, tr::rich),
											.duration = 6 * crl::time(1000)
										});
									}
								}
							};
							SingleChoiceBox(box, {
								.title = tr::ayu_TranslationProvider(),
								.options = optionLabels,
								.initialSelection = getIndex(settings->translationProvider()),
								.callback = save,
							});
						}));
			}
		},
	});
	if (button) {
		ayu.addBetaBadge(button);
	}

	builder.scope([&] {
		builder.addButton({
			.id = u"ayu/translationCustomUrl"_q,
			.title = tr::ayu_TranslationCustomUrl(),
			.st = &st::settingsButtonNoIcon,
			.label = settings->translationCustomUrlValue(),
			.onClick = [=] {
				auto box = Box<EditMarkBox>(
					tr::ayu_TranslationCustomUrl(),
					settings->translationCustomUrl(),
					QStringLiteral("https://index-translate.bilibili.com/v1"),
					[=](const QString &value) {
						AyuSettings::getInstance().setTranslationCustomUrl(value.trimmed());
					});
				Ui::show(std::move(box));
			},
		});
		builder.addButton({
			.id = u"ayu/translationCustomModel"_q,
			.title = tr::ayu_TranslationCustomModel(),
			.st = &st::settingsButtonNoIcon,
			.label = settings->translationCustomModelValue(),
			.onClick = [=] {
				if (const auto controller = Core::App().activeWindow()->sessionController()) {
					ShowTranslationModelPicker(controller);
				}
			},
		});
	}, settings->translationProviderValue()
		| rpl::map([](TranslationProvider p) {
			return p == TranslationProvider::IndexTranslate;
		}));
}

void BuildDownloadAcceleration(AyuSectionBuilder &ayu) {
	ayu.addSettingToggle({
		.id = u"ayu/accelerateFileDownloads"_q,
		.title = tr::ayu_AccelerateFileDownloads(),
		.getter = &AyuSettings::accelerateFileDownloads,
		.setter = &AyuSettings::setAccelerateFileDownloads,
	});
}

void BuildShowPeerId(SectionBuilder &builder) {
	auto *settings = &AyuSettings::getInstance();

	const auto options = std::vector{
		QString(tr::ayu_SettingsShowID_Hide(tr::now)),
		QString("Telegram API"),
		QString("Bot API")
	};

	auto currentVal = AyuSettings::getInstance().showPeerIdValue()
		| rpl::map([=](PeerIdDisplay val) {
			return options[static_cast<int>(val)];
		});

	const auto controller = builder.controller();
	builder.addButton({
		.id = u"ayu/showPeerId"_q,
		.altIds = { u"ayu/showIdAndDc"_q },
		.title = tr::ayu_SettingsShowID(),
		.st = &st::settingsButtonNoIcon,
		.label = std::move(currentVal),
		.onClick = [=] {
			controller->show(Box(
				[=](not_null<Ui::GenericBox*> box) {
					const auto save = [=](int index) {
						AyuSettings::getInstance().setShowPeerId(
							static_cast<PeerIdDisplay>(index));
					};
					SingleChoiceBox(box, {
						.title = tr::ayu_SettingsShowID(),
						.options = options,
						.initialSelection = static_cast<int>(settings->showPeerId()),
						.callback = save,
					});
				}));
		},
	});
}

void BuildQoLToggles(SectionBuilder &builder, AyuSectionBuilder &ayu) {
	auto *settings = &AyuSettings::getInstance();

	BuildTranslator(builder, ayu);
	ayu.addSectionDivider();

	builder.addSubsectionTitle(tr::ayu_CategoryGeneral());

	const auto controller = builder.controller();
	BuildDownloadAcceleration(ayu);
	ayu.addSectionDivider();
	ayu.addToggle({
		.id = u"ayu/disableStories"_q,
		.altIds = { u"ayu/hideStories"_q },
		.title = tr::ayu_DisableStories(),
		.getter = [=] { return settings->disableStories(); },
		.setter = [=](bool enabled) {
			AyuSettings::getInstance().setDisableStories(enabled);
			ShowRestartPrompt(controller);
		},
	});

	ayu.addSettingToggle({
		.id = u"ayu/disableOpenLinkWarning"_q,
		.title = tr::ayu_DisableOpenLinkWarning(),
		.getter = &AyuSettings::disableOpenLinkWarning,
		.setter = &AyuSettings::setDisableOpenLinkWarning,
	});

	ayu.addCollapsibleToggle({
		.id = u"ayu/similarChannels"_q,
		.title = tr::ayu_DisableSimilarChannels(),
		.checkboxes = {
			NestedEntry{
				tr::ayu_CollapseSimilarChannels(tr::now),
				[] { return AyuSettings::getInstance().collapseSimilarChannels(); },
				[](bool v) { AyuSettings::getInstance().setCollapseSimilarChannels(v); }
			},
			NestedEntry{
				tr::ayu_HideSimilarChannelsTab(tr::now),
				[] { return AyuSettings::getInstance().hideSimilarChannels(); },
				[](bool v) { AyuSettings::getInstance().setHideSimilarChannels(v); }
			}
		},
		.toggledWhenAll = true,
	});

	ayu.addSettingToggle({
		.id = u"ayu/disableNotificationsDelay"_q,
		.title = tr::ayu_DisableNotificationsDelay(),
		.getter = &AyuSettings::disableNotificationsDelay,
		.setter = &AyuSettings::setDisableNotificationsDelay,
	});

	ayu.addSectionDivider();

	const auto zalgoButton = builder.addButton({
		.id = u"ayu/filterZalgo"_q,
		.title = tr::ayu_FilterZalgo(),
		.st = &st::settingsButtonNoIcon,
		.toggled = rpl::single(settings->filterZalgo()),
	});
	if (zalgoButton) {
		zalgoButton->toggledValue(
		) | rpl::filter(
			[=](bool enabled) {
				return (enabled != settings->filterZalgo());
			}
		) | on_next(
			[=](bool enabled) {
				AyuSettings::getInstance().setFilterZalgo(enabled);
				ShowRestartPrompt(controller);
			},
			zalgoButton->lifetime());
		ayu.addBetaBadge(zalgoButton);
	}

	ayu.addSettingToggle({
		.id = u"ayu/improveLinkPreviews"_q,
		.title = tr::ayu_ImproveLinkPreviews(),
		.getter = &AyuSettings::improveLinkPreviews,
		.setter = &AyuSettings::setImproveLinkPreviews,
	});
	ayu.addCollapsibleToggle({
		.id = u"ayu/confirmations"_q,
		.title = tr::ayu_ConfirmationsTitle(),
		.checkboxes = {
			NestedEntry{
				tr::ayu_StickerConfirmation(tr::now),
				[] { return AyuSettings::getInstance().stickerConfirmation(); },
				[](bool v) { AyuSettings::getInstance().setStickerConfirmation(v); }
			},
			NestedEntry{
				tr::ayu_GIFConfirmation(tr::now),
				[] { return AyuSettings::getInstance().gifConfirmation(); },
				[](bool v) { AyuSettings::getInstance().setGifConfirmation(v); }
			},
			NestedEntry{
				tr::ayu_VoiceConfirmation(tr::now),
				[] { return AyuSettings::getInstance().voiceConfirmation(); },
				[](bool v) { AyuSettings::getInstance().setVoiceConfirmation(v); }
			},
			NestedEntry{
				tr::ayu_RoundConfirmation(tr::now),
				[] { return AyuSettings::getInstance().roundConfirmation(); },
				[](bool v) { AyuSettings::getInstance().setRoundConfirmation(v); }
			}
		},
		.toggledWhenAll = false,
	});
	ayu.addSettingToggle({
		.id = u"ayu/showMessageSeconds"_q,
		.altIds = { u"ayu/formatTimeWithSeconds"_q },
		.title = tr::ayu_SettingsShowMessageSeconds(),
		.getter = &AyuSettings::showMessageSeconds,
		.setter = &AyuSettings::setShowMessageSeconds,
	});

	BuildShowPeerId(builder);

	ayu.addSectionDivider();

	builder.addSubsectionTitle(rpl::single(QString("Webview")));

	ayu.addSettingToggle({
		.id = u"ayu/spoofWebviewAsAndroid"_q,
		.title = tr::ayu_SettingsSpoofWebviewAsAndroid(),
		.getter = &AyuSettings::spoofWebviewAsAndroid,
		.setter = &AyuSettings::setSpoofWebviewAsAndroid,
	});

	ayu.addCollapsibleToggle({
		.id = u"ayu/biggerWindow"_q,
		.title = tr::ayu_SettingsBiggerWindow(),
		.checkboxes = {
			NestedEntry{
				tr::ayu_SettingsIncreaseWebviewHeight(tr::now),
				[] { return AyuSettings::getInstance().increaseWebviewHeight(); },
				[](bool v) { AyuSettings::getInstance().setIncreaseWebviewHeight(v); }
			},
			NestedEntry{
				tr::ayu_SettingsIncreaseWebviewWidth(tr::now),
				[] { return AyuSettings::getInstance().increaseWebviewWidth(); },
				[](bool v) { AyuSettings::getInstance().setIncreaseWebviewWidth(v); }
			}
		},
		.toggledWhenAll = false,
	});
}

const auto kMeta = BuildHelper({
	.id = AyuGeneral::Id(),
	.parentId = AyuMain::Id(),
	.title = &tr::ayu_CategoryGeneral,
	.icon = &st::menuIconShowAll,
}, [](SectionBuilder &builder) {
	auto ayu = AyuSectionBuilder(builder);

	builder.addSkip();
	BuildQoLToggles(builder, ayu);
	builder.addSkip();
});

} // namespace

rpl::producer<QString> AyuGeneral::title() {
	return tr::ayu_CategoryGeneral();
}

AyuGeneral::AyuGeneral(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

void AyuGeneral::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kMeta.build);
	Ui::ResizeFitChild(this, content);
}

Type AyuGeneralId() {
	return AyuGeneral::Id();
}

} // namespace Settings
