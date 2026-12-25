// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#include "ayu/features/translator/implementations/index_translate.h"

#include "ayu/ayu_settings.h"
#include "ayu/features/translator/html_parser.h"

#include <memory>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace Ayu::Translator {

namespace {

constexpr auto kDefaultApiBase = "https://index-translate.bilibili.com/v1";
constexpr auto kDefaultModel = "Index-Translate-35B-A3B";
constexpr auto kTimeoutMs = 60000;
constexpr auto kMaxTokens = 1024;

QString languageName(const QString &code) {
	static const auto names = std::vector<std::pair<QString, QString>>{
		{QStringLiteral("en"), QStringLiteral("英语")},
		{QStringLiteral("zh"), QStringLiteral("中文")},
		{QStringLiteral("de"), QStringLiteral("德语")},
		{QStringLiteral("fr"), QStringLiteral("法语")},
		{QStringLiteral("es"), QStringLiteral("西班牙语")},
		{QStringLiteral("ja"), QStringLiteral("日语")},
		{QStringLiteral("ko"), QStringLiteral("韩语")},
		{QStringLiteral("pt"), QStringLiteral("葡萄牙语")},
		{QStringLiteral("ru"), QStringLiteral("俄语")},
		{QStringLiteral("ar"), QStringLiteral("阿拉伯语")},
		{QStringLiteral("it"), QStringLiteral("意大利语")},
		{QStringLiteral("nl"), QStringLiteral("荷兰语")},
		{QStringLiteral("pl"), QStringLiteral("波兰语")},
		{QStringLiteral("ro"), QStringLiteral("罗马尼亚语")},
		{QStringLiteral("sv"), QStringLiteral("瑞典语")},
		{QStringLiteral("tr"), QStringLiteral("土耳其语")},
		{QStringLiteral("hi"), QStringLiteral("印地语")},
		{QStringLiteral("vi"), QStringLiteral("越南语")},
		{QStringLiteral("th"), QStringLiteral("泰语")},
		{QStringLiteral("id"), QStringLiteral("印尼语")},
		{QStringLiteral("ms"), QStringLiteral("马来语")},
		{QStringLiteral("fil"), QStringLiteral("菲律宾语")},
		{QStringLiteral("uk"), QStringLiteral("乌克兰语")},
		{QStringLiteral("fa"), QStringLiteral("波斯语")},
		{QStringLiteral("cs"), QStringLiteral("捷克语")},
		{QStringLiteral("el"), QStringLiteral("希腊语")},
		{QStringLiteral("da"), QStringLiteral("丹麦语")},
		{QStringLiteral("hu"), QStringLiteral("匈牙利语")},
		{QStringLiteral("fi"), QStringLiteral("芬兰语")},
		{QStringLiteral("nb"), QStringLiteral("书面挪威语")},
		{QStringLiteral("sk"), QStringLiteral("斯洛伐克语")},
		{QStringLiteral("bg"), QStringLiteral("保加利亚语")},
	};
	const auto i = ranges::find(
		names,
		code,
		&std::pair<QString, QString>::first);
	return (i != end(names)) ? i->second : QString();
}

// WHY: the model is trained to answer with the translation only, and
// a <think> block would otherwise leak into the chat bubble.
QString stripThink(QString text) {
	static const auto kClose = QStringLiteral("</think>");
	if (const auto pos = text.indexOf(kClose); pos >= 0) {
		text = text.mid(pos + kClose.size());
	}
	return text.trimmed();
}

QByteArray buildRequestBody(
		const QString &text,
		const QString &targetName,
		const QString &model) {
	const auto prompt = QStringLiteral(
		"请将以下文本翻译为%1，直接输出翻译结果，不要进行任何解释。\n\n%2"
	).arg(targetName, text.trimmed());

	auto message = QJsonObject();
	message.insert(QStringLiteral("role"), QStringLiteral("user"));
	message.insert(QStringLiteral("content"), prompt);

	auto messages = QJsonArray();
	messages.append(message);

	auto thinking = QJsonObject();
	thinking.insert(QStringLiteral("enable_thinking"), false);

	auto root = QJsonObject();
	root.insert(QStringLiteral("model"), model);
	root.insert(QStringLiteral("messages"), messages);
	root.insert(QStringLiteral("temperature"), 0.0);
	root.insert(QStringLiteral("max_tokens"), kMaxTokens);
	root.insert(QStringLiteral("stream"), false);
	root.insert(QStringLiteral("chat_template_kwargs"), thinking);

	return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

}

IndexTranslateTranslator &IndexTranslateTranslator::instance() {
	static IndexTranslateTranslator inst;
	return inst;
}

IndexTranslateTranslator::IndexTranslateTranslator(QObject *parent)
	: MultiThreadTranslator(parent) {
}

QSet<QString> IndexTranslateTranslator::supportedLanguages() const {
	static const QSet<QString> languages = {
		QStringLiteral("en"), QStringLiteral("zh"), QStringLiteral("de"),
		QStringLiteral("fr"), QStringLiteral("es"), QStringLiteral("ja"),
		QStringLiteral("ko"), QStringLiteral("pt"), QStringLiteral("ru"),
		QStringLiteral("ar"), QStringLiteral("it"), QStringLiteral("nl"),
		QStringLiteral("pl"), QStringLiteral("ro"), QStringLiteral("sv"),
		QStringLiteral("tr"), QStringLiteral("hi"), QStringLiteral("vi"),
		QStringLiteral("th"), QStringLiteral("id"), QStringLiteral("ms"),
		QStringLiteral("fil"), QStringLiteral("uk"), QStringLiteral("fa"),
		QStringLiteral("cs"), QStringLiteral("el"), QStringLiteral("da"),
		QStringLiteral("hu"), QStringLiteral("fi"), QStringLiteral("nb"),
		QStringLiteral("sk"), QStringLiteral("bg"),
	};
	return languages;
}

int IndexTranslateTranslator::getConcurrencyLimit() const {
	return 2;
}

int IndexTranslateTranslator::getMaxRetries() const {
	return 3;
}

int IndexTranslateTranslator::getBaseWaitTimeMs() const {
	return 2000;
}

QPointer<QNetworkReply> IndexTranslateTranslator::startSingleTranslation(
	const MultiThreadArgs &args
) {
	const auto &text = args.parsedData.text;
	const auto &toLang = args.parsedData.toLang;
	const auto onSuccess = args.onSuccess;
	const auto onFail = args.onFail;

	if (text.empty() || toLang.isEmpty()) {
		if (onFail) onFail();
		return nullptr;
	}

	const auto &settings = AyuSettings::getInstance();
	auto base = settings.translationCustomUrl().trimmed();
	if (base.isEmpty()) {
		base = QString::fromLatin1(kDefaultApiBase);
	}
	while (base.endsWith(QLatin1Char('/'))) {
		base.chop(1);
	}
	if (base.endsWith(QStringLiteral("/chat/completions"))) {
		base.chop(QStringLiteral("/chat/completions").size());
	}
	auto model = settings.translationCustomModel().trimmed();
	if (model.isEmpty()) {
		model = QString::fromLatin1(kDefaultModel);
	}

	const auto targetName = languageName(toLang.trimmed().toLower());
	if (targetName.isEmpty()) {
		if (onFail) onFail();
		return nullptr;
	}

	QNetworkRequest req(QUrl(base + QStringLiteral("/chat/completions")));
	req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
	req.setRawHeader(QByteArrayLiteral("Accept"), QByteArrayLiteral("application/json"));
	req.setRawHeader(QByteArrayLiteral("User-Agent"), QByteArrayLiteral("AyuGramDesktop"));

	const auto body = buildRequestBody(text.text, targetName, model);
	QPointer<QNetworkReply> reply = _nam.post(req, body);

	auto timer = new QTimer(reply);
	timer->setSingleShot(true);
	timer->setInterval(kTimeoutMs);
	QObject::connect(timer,
					 &QTimer::timeout,
					 reply,
					 [reply]
					 {
						 if (!reply) return;
						 if (reply->isRunning()) reply->abort();
					 });
	timer->start();

	QObject::connect(reply,
					 &QNetworkReply::finished,
					 reply,
					 [reply, onSuccess = onSuccess, onFail = onFail, timer]
					 {
						 if (!reply) return;
						 timer->stop();
						 const auto guard = std::unique_ptr<QNetworkReply, void(*)(QNetworkReply *)>(
							 reply,
							 [](QNetworkReply *r) { r->deleteLater(); });
						 if (reply->error() != QNetworkReply::NoError) {
							 if (onFail) onFail();
							 return;
						 }
						 const auto body = reply->readAll();
						 QJsonParseError parseError{};
						 const auto doc = QJsonDocument::fromJson(body, &parseError);
						 if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
							 if (onFail) onFail();
							 return;
						 }
						 const auto choices = doc.object().value(QStringLiteral("choices")).toArray();
						 if (choices.isEmpty() || !choices.at(0).isObject()) {
							 if (onFail) onFail();
							 return;
						 }
						 const auto message = choices.at(0).toObject().value(QStringLiteral("message")).toObject();
						 const auto translated = stripThink(message.value(QStringLiteral("content")).toString());
						 if (translated.isEmpty()) {
							 if (onFail) onFail();
							 return;
						 }
						 if (onSuccess) onSuccess(shouldWrapInHtml()
													  ? Html::htmlToEntities(translated)
													  : TextWithEntities{translated});
					 });

	return reply;
}

}
