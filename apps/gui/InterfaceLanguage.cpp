#include "InterfaceLanguage.h"

#include "Common.h"
#include "Settings.h"

#include <lexiglance/core/Interface.h>
#include <lexiglance/core/Log.h>

#include <QAbstractItemView>
#include <QComboBox>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QLocale>
#include <QPointer>
#include <QTranslator>

#include <algorithm>
#include <array>
#include <utility>

namespace lexiglance::gui
{

	namespace
	{

		// Qt's own texts in the windows used here.
		[[maybe_unused]] constexpr std::array qt_texts{
			QT_TR_NOOP( "OK" ),
			QT_TR_NOOP( "Cancel" ),
			QT_TR_NOOP( "Close" ),
			QT_TR_NOOP( "&Yes" ),
			QT_TR_NOOP( "&No" ),
			QT_TR_NOOP( "Show Details..." ),
			QT_TR_NOOP( "Hide Details..." ),
			QT_TR_NOOP( "&Undo" ),
			QT_TR_NOOP( "&Redo" ),
			QT_TR_NOOP( "Cu&t" ),
			QT_TR_NOOP( "&Copy" ),
			QT_TR_NOOP( "Copy &Link Location" ),
			QT_TR_NOOP( "&Paste" ),
			QT_TR_NOOP( "Delete" ),
			QT_TR_NOOP( "Select All" ),
			QT_TR_NOOP( "&Select All" ),
			QT_TR_NOOP( "&Step up" ),
			QT_TR_NOOP( "Step &down" ),
			QT_TR_NOOP( "&Basic colors" ),
			QT_TR_NOOP( "&Custom colors" ),
			QT_TR_NOOP( "&Add to Custom Colors" ),
			QT_TR_NOOP( "&Pick Screen Color" ),
			QT_TR_NOOP( "Hu&e:" ),
			QT_TR_NOOP( "&Sat:" ),
			QT_TR_NOOP( "&Val:" ),
			QT_TR_NOOP( "&Red:" ),
			QT_TR_NOOP( "&Green:" ),
			QT_TR_NOOP( "Bl&ue:" ),
			QT_TR_NOOP( "A&lpha channel:" ),
			QT_TR_NOOP( "&HTML:" ),
			QT_TR_NOOP( "Look in:" ),
			QT_TR_NOOP( "File &name:" ),
			QT_TR_NOOP( "Files of type:" ),
			QT_TR_NOOP( "&Open" ),
			QT_TR_NOOP( "&Save" ),
			QT_TR_NOOP( "&Choose" ),
			QT_TR_NOOP( "Directory:" ),
			QT_TR_NOOP( "Host %1 not found" ),
			QT_TR_NOOP( "Host unreachable" ),
			QT_TR_NOOP( "Network unreachable" ),
			QT_TR_NOOP( "Connection refused" ),
			QT_TR_NOOP( "Connection closed" ),
			QT_TR_NOOP( "Connection timed out" ),
			QT_TR_NOOP( "Socket operation timed out" ),
			QT_TR_NOOP( "Error transferring %1 - server replied with status code %2" ),
			QT_TR_NOOP( "Error transferring %1 - server replied: %2" ),
			QT_TR_NOOP( "Permission denied" ),
			QT_TR_NOOP( "No such file or directory" ),
			QT_TR_NOOP( "No space left on device" ),
			QT_TR_NOOP( "Process failed to start" ),
		};

		// Whatever the class a text is in: the same English text has one translation.
		class Catalogue final : public QTranslator
		{
		public:
			[[nodiscard]] bool isEmpty() const override
			{
				return false;
			}

			[[nodiscard]] QString translate( const char* /*context*/, const char* source, const char* /*disambiguation*/, int /*n*/ ) const override
			{
				const auto found = source != nullptr ? text::find( source ) : std::nullopt;
				return found ? qs( *found ) : QString();
			}
		};

		std::string& inUse()
		{
			static std::string code = "en";
			return code;
		}

		QLocale& dates()
		{
			static QLocale locale;
			return locale;
		}

	} // namespace

	void useInterfaceLanguage( std::string_view setting )
	{
		static const QLocale system;
		static Catalogue     catalogue;
		static const bool    installed = QCoreApplication::installTranslator( &catalogue );
		( void )installed;
		inUse() = text::use( setting );
		const QLocale own( qs( inUse() ) );
		// The system's own way of writing dates and numbers, unless it is another language's.
		dates() = system.language() == own.language() ? system : own;
		QLocale::setDefault( dates().zeroDigit() == QStringLiteral( "0" ) ? dates() : QLocale( QLocale::English ) );
		QGuiApplication::setLayoutDirection( own.textDirection() );
		log::info( "the interface is in \"{}\"{}", inUse(), setting.empty() ? ", as the system" : "" );
	}

	const QLocale& dateLocale()
	{
		return dates();
	}

	const std::string& interfaceLanguage()
	{
		return inUse();
	}

	QComboBox* interfaceLanguageBox( Settings& settings )
	{
		auto* box = new QComboBox();
		box->addItem( QString(), QString() );
		for ( const std::string system = text::resolve( {} ); const text::Language& language : text::languages() )
		{
			box->addItem( qs( language.name ), qs( language.code ) );
			if ( language.code == system )
			{
				box->setItemText( 0, tr( "As the system (%1)" ).arg( qs( language.name ) ) );
			}
		}
		box->setAccessibleName( tr( "Language of Lexiglance" ) );
		box->setMaxVisibleItems( 12 );
		// The list also has padding and a scroll bar, so it is wider than the box.
		box->view()->setMinimumWidth( box->view()->sizeHintForColumn( 0 ) + 48 );
		QObject::connect( box, &QComboBox::activated, box, [box, &settings] {
			auto config               = settings.config();
			config.interface_language = ss( box->currentData().toString() );
			settings.replace( std::move( config ) );
		} );
		const auto show = [box = QPointer( box ), &settings] {
			if ( box != nullptr )
			{
				// A language that is gone (the user's own file) shows as the system's.
				box->setCurrentIndex( std::max( 0, box->findData( qs( settings.config().interface_language ) ) ) );
				box->setEnabled( settings.loaded() );
			}
		};
		settings.onChanged( show );
		show();
		return box;
	}

} // namespace lexiglance::gui
