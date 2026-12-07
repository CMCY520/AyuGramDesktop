// This is the source code of AyuGram for Desktop.
//
// We do not and cannot prevent the use of our code,
// but be respectful and credit the original author.
//
// Copyright @Radolyn, 2026
#pragma once

#include "ayu/features/translator/implementations/base.h"

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QString>

namespace Ayu::Translator {

class IndexTranslateTranslator final : public MultiThreadTranslator
{
	Q_OBJECT

public:
	static IndexTranslateTranslator &instance();

	[[nodiscard]] QSet<QString> supportedLanguages() const override;

	[[nodiscard]] int getConcurrencyLimit() const override;
	[[nodiscard]] int getMaxRetries() const override;
	[[nodiscard]] int getBaseWaitTimeMs() const override;

	[[nodiscard]] QPointer<QNetworkReply> startSingleTranslation(
		const MultiThreadArgs &args
	) override;

private:
	explicit IndexTranslateTranslator(QObject *parent = nullptr);

	QNetworkAccessManager _nam;
};

}
