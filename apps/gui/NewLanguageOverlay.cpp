#include "NewLanguageOverlay.h"

#include "Common.h"
#include "Downloader.h"

#include <lexiglance/language/Addon.h>
#include <lexiglance/language/Language.h>

#include <QCompleter>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QUrl>

#include <algorithm>
#include <iterator>
#include <utility>
#include <vector>

namespace lexiglance::gui
{

	namespace
	{

		namespace addon = lang::addon;

		// ISO 639-1 where there is one, as wty and the language files use.
		QString codeOf( QLocale::Language language )
		{
			return QLocale::languageToCode( language );
		}

		// Every language Qt has a name and a code of, by name.
		std::vector<std::pair<QString, QLocale::Language>> knownLanguages()
		{
			std::vector<std::pair<QString, QLocale::Language>> out;
			for ( int value = QLocale::C + 1; value <= QLocale::LastLanguage; ++value )
			{
				const auto language = static_cast<QLocale::Language>( value );
				if ( const QString name = QLocale::languageToString( language ); !codeOf( language ).isEmpty() && name != QStringLiteral( "Unknown" ) )
				{
					out.emplace_back( name, language );
				}
			}
			std::ranges::sort( out, {}, &std::pair<QString, QLocale::Language>::first );
			const auto twice = std::ranges::unique( out, {}, &std::pair<QString, QLocale::Language>::first );
			out.erase( twice.begin(), twice.end() );
			return out;
		}

		// The alphabet it is written in, as Qt knows it.
		const addon::Alphabet* alphabetOf( QLocale::Language language )
		{
			QString script = QLocale::scriptToCode( QLocale( language ).script() );
			if ( script == QStringLiteral( "Hans" ) || script == QStringLiteral( "Hant" ) )
			{
				script = QStringLiteral( "Hani" );
			}
			const auto all = addon::alphabets();
			const auto it  = std::ranges::find( all, ss( script ), &addon::Alphabet::script );
			return it != all.end() ? &*it : nullptr;
		}

		QLabel* wrapped()
		{
			auto* label = new QLabel();
			label->setWordWrap( true );
			label->setTextFormat( Qt::PlainText );
			return label;
		}

	} // namespace

	NewLanguageOverlay::NewLanguageOverlay( std::function<QString( const std::string& )> make, QWidget* parent ) :
		CardOverlay( 560, parent ),
		make_( std::move( make ) ),
		downloader_( new Downloader( this ) ),
		language_( new QComboBox() ),
		code_( new QLineEdit() ),
		alphabet_( new QComboBox() ),
		letters_( new QLineEdit() ),
		notes_( wrapped() ),
		problem_( wrapped() ),
		make_button_( new QPushButton( QStringLiteral( "Create" ) ) ),
		wait_( new QTimer( this ) )
	{
		auto* layout = cardLayout();
		layout->addWidget( cardTitle( QStringLiteral( "New language" ) ) );

		auto* form = new QFormLayout();
		form->setFieldGrowthPolicy( QFormLayout::AllNonFixedFieldsGrow );
		language_->setEditable( true );
		language_->setInsertPolicy( QComboBox::NoInsert );
		for ( const auto& [name, language] : knownLanguages() )
		{
			language_->addItem( name, static_cast<int>( language ) );
		}
		language_->completer()->setCompletionMode( QCompleter::PopupCompletion );
		language_->completer()->setFilterMode( Qt::MatchContains );
		language_->lineEdit()->setPlaceholderText( QStringLiteral( "Name or code, such as Spanish or es" ) );
		form->addRow( QStringLiteral( "Language" ), language_ );
		code_->setMaxLength( 16 );
		code_->setToolTip( QStringLiteral( "The short name of the language: its ISO 639 code where it has one" ) );
		form->addRow( QStringLiteral( "Code" ), code_ );
		for ( const addon::Alphabet& alphabet : addon::alphabets() )
		{
			alphabet_->addItem( qs( alphabet.name ) );
		}
		form->addRow( QStringLiteral( "Alphabet" ), alphabet_ );
		letters_->setPlaceholderText( QStringLiteral( "Optional, such as ñ" ) );
		letters_->setToolTip( QStringLiteral( "Letters that tell it from other languages in the same alphabet, or that the alphabet lacks" ) );
		form->addRow( QStringLiteral( "Special letters" ), letters_ );
		layout->addLayout( form );

		layout->addWidget( notes_ );
		QFont bold = problem_->font();
		bold.setBold( true );
		problem_->setFont( bold );
		layout->addWidget( problem_ );

		auto* footer = new QHBoxLayout();
		footer->addStretch( 1 );
		auto* cancel = new QPushButton( QStringLiteral( "Cancel" ) );
		footer->addWidget( cancel );
		make_button_->setProperty( "primary", true );
		footer->addWidget( make_button_ );
		layout->addLayout( footer );

		wait_->setSingleShot( true );
		wait_->setInterval( 400 );
		connect( wait_, &QTimer::timeout, this, [this] { lookForDictionary(); } );
		connect( language_, &QComboBox::currentTextChanged, this, [this] { languageChanged(); } );
		connect( code_, &QLineEdit::textChanged, this, [this] { describe(); } );
		connect( alphabet_, &QComboBox::currentIndexChanged, this, [this] { describe(); } );
		connect( letters_, &QLineEdit::textChanged, this, [this] { describe(); } );
		connect( cancel, &QPushButton::clicked, this, [this] { hide(); } );
		connect( make_button_, &QPushButton::clicked, this, [this] { this->make(); } );
	}

	void NewLanguageOverlay::open()
	{
		language_->setCurrentIndex( -1 );
		language_->clearEditText();
		alphabet_->setCurrentIndex( 0 );
		letters_->clear();
		languageChanged();
		popUp();
		language_->setFocus();
	}

	void NewLanguageOverlay::languageChanged()
	{
		const QString typed = language_->currentText().trimmed();
		int           row   = language_->findText( typed, Qt::MatchFixedString );
		if ( row < 0 && ( typed.size() == 2 || typed.size() == 3 ) )
		{
			for ( int i = 0; i < language_->count() && row < 0; ++i )
			{
				row = codeOf( static_cast<QLocale::Language>( language_->itemData( i ).toInt() ) ) == typed.toLower() ? i : -1;
			}
		}
		known_.reset();
		name_ = typed;
		if ( row >= 0 )
		{
			known_ = static_cast<QLocale::Language>( language_->itemData( row ).toInt() );
			name_  = language_->itemText( row );
			if ( const auto* alphabet = alphabetOf( *known_ ) )
			{
				const QSignalBlocker blocker( alphabet_ );
				alphabet_->setCurrentIndex( static_cast<int>( alphabet - addon::alphabets().data() ) );
			}
		}
		{
			const QSignalBlocker blocker( code_ );
			code_->setText( known_ ? codeOf( *known_ ) : qs( addon::codeFor( ss( typed ) ) ) );
		}
		// The same code is asked about only once its language is known.
		asked_.clear();
		describe();
	}

	void NewLanguageOverlay::describe()
	{
		const std::string      code     = ss( code_->text().trimmed() );
		const addon::Alphabet& alphabet = addon::alphabets()[static_cast<std::size_t>( std::max( 0, alphabet_->currentIndex() ) )];
		if ( asked_ != qs( code ) )
		{
			asked_ = qs( code );
			dictionary_.reset();
			wait_->start();
		}

		QStringList lines;
		if ( !code.empty() && known_ )
		{
			lines << ( !dictionary_ ? QStringLiteral( "Dictionary: looking for one made from Wiktionary..." ) : *dictionary_ ? QStringLiteral( "Dictionary: Wiktionary %1-English, to download once the language is made." ).arg( name_ )
			                                                                                                                 : QStringLiteral( "Dictionary: none found to download. Any Yomitan dictionary of the language can be imported from a file." ) );
		}
		else if ( !code.empty() )
		{
			lines << QStringLiteral( "Dictionary: any Yomitan dictionary of the language, imported from a file." );
		}
		if ( alphabet.right_to_left )
		{
			lines << QStringLiteral( "Right-to-left text works only in part: words are found on the Search page and in selected text. Pointing at a word often finds nothing, and OCR reads the letters in the wrong order." );
		}
		else if ( alphabet.ocr )
		{
			lines << ( alphabet.paddle.empty() ? QStringLiteral( "OCR: the usual model reads this alphabet." ) : QStringLiteral( "OCR: PaddleOCR has a model for this alphabet (about 10 MB), to download on the Scanning page." ) );
		}
		else
		{
			lines << QStringLiteral( "OCR: PaddleOCR has no model for this alphabet, so words are found only in programs that share their text%1." ).arg( known_ && !addon::tesseractName( ss( QLocale::languageToCode( *known_, QLocale::ISO639Part2T ) ) ).empty() ? QStringLiteral( ", or with Tesseract" ) : QString() );
		}
		if ( lang::writtenInCode( code ) )
		{
			lines.clear();
		}
		else if ( lang::builtIn( code ) )
		{
			lines << QStringLiteral( "It takes the place of the built-in %1, which is back once this one is removed." ).arg( qs( lang::findLanguage( code )->name() ) );
		}
		else if ( std::ranges::contains( lang::ownLanguages(), code, &lang::OwnLanguage::code ) && !code.empty() )
		{
			lines << QStringLiteral( "It takes the place of the added language with this code." );
			if ( addon::bringsModels( code ) )
			{
				lines << QStringLiteral( "The models that came with that one are deleted." );
			}
		}
		notes_->setText( lines.join( u'\n' ) );
		notes_->setVisible( !code.empty() );

		QString problem;
		if ( lang::writtenInCode( code ) )
		{
			problem = QStringLiteral( "%1 is built into Lexiglance and needs nothing more." ).arg( qs( lang::findLanguage( code )->name() ) );
		}
		else if ( alphabet.ranges.empty() && letters_->text().trimmed().isEmpty() && !code.empty() )
		{
			problem = QStringLiteral( "Type the letters of the alphabet under Special letters." );
		}
		problem_->setText( problem );
		problem_->setVisible( !problem.isEmpty() );
		make_button_->setEnabled( problem.isEmpty() && !code.empty() && !name_.isEmpty() && ( !known_ || dictionary_ ) );
		if ( isVisible() )
		{
			place();
		}
	}

	void NewLanguageOverlay::lookForDictionary()
	{
		// A made-up language has none there.
		if ( asked_.isEmpty() || !known_ )
		{
			return;
		}
		downloader_->resolve( QUrl( qs( addon::dictionaryAddress( ss( asked_ ) ) ) ), [this, asked = asked_]( const QUrl& url, const QString& error ) {
			if ( asked == asked_ )
			{
				// Offered too when nobody could be asked: most languages have one.
				dictionary_ = error.isEmpty() || url.isEmpty();
				describe();
			}
		} );
	}

	void NewLanguageOverlay::make()
	{
		// In both cases, as they are met at the start of a sentence too.
		QString letters;
		for ( const char32_t c : letters_->text().toUcs4() )
		{
			for ( const char32_t either : { c, QChar::toLower( c ), QChar::toUpper( c ) } )
			{
				letters += QString::fromUcs4( &either, 1 );
			}
		}
		addon::Draft draft{
			.code       = ss( code_->text().trimmed() ),
			.name       = ss( name_ ),
			.alphabet   = &addon::alphabets()[static_cast<std::size_t>( std::max( 0, alphabet_->currentIndex() ) )],
			.letters    = ss( letters ),
			.dictionary = dictionary_.value_or( false ),
		};
		if ( known_ )
		{
			// Its own name is a word every dictionary of it has.
			const QLocale locale( *known_ );
			draft.sample    = locale.language() == *known_ ? ss( locale.nativeLanguageName() ) : std::string();
			draft.tesseract = std::string( addon::tesseractName( ss( QLocale::languageToCode( *known_, QLocale::ISO639Part2T ) ) ) );
		}
		if ( const QString error = make_( addon::compose( draft ) ); !error.isEmpty() )
		{
			problem_->setText( error );
			problem_->show();
			place();
			return;
		}
		hide();
	}

} // namespace lexiglance::gui
