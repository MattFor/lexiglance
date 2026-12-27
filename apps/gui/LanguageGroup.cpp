#include "LanguageGroup.h"

#include "LanguageOverlay.h"
#include "Settings.h"

#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace lexiglance::gui
{

	namespace
	{

		// On the first column: the code of a language in use, and the place in ownLanguages() of a file of the user's.
		constexpr int code_role = Qt::UserRole;
		constexpr int own_role  = Qt::UserRole + 1;

		QLabel* note( const QString& text )
		{
			auto* label = new QLabel( text );
			label->setWordWrap( true );
			label->setEnabled( false );
			return label;
		}

	} // namespace

	LanguageGroup::LanguageGroup( Context context, std::function<void()> toggled, QWidget* parent ) :
		QGroupBox( QStringLiteral( "Languages" ), parent ),
		context_( std::move( context ) ),
		toggled_( std::move( toggled ) ),
		list_( new QTreeWidget() ),
		details_( new QLabel() ),
		share_( new QPushButton( QIcon::fromTheme( QStringLiteral( "document-send" ) ), QStringLiteral( "Share..." ) ) ),
		remove_( new QPushButton( QIcon::fromTheme( QStringLiteral( "edit-delete" ) ), QStringLiteral( "Remove..." ) ) ),
		form_( new QFormLayout() )
	{
		auto* layout = new QVBoxLayout( this );
		layout->addWidget( note( QStringLiteral( "Text in the ticked languages is looked up. Fewer languages make lookups and OCR faster; at least one must stay on. "
		                                         "Others can be added: from a file somebody shared, which can also be dropped on this window, or made here." ) ) );

		auto* toolbar = new QHBoxLayout();
		auto* install = new QPushButton( QIcon::fromTheme( QStringLiteral( "document-open" ) ), QStringLiteral( "Install from file..." ) );
		auto* create  = new QPushButton( QStringLiteral( "New language..." ) );
		install->setToolTip( QStringLiteral( "A language somebody shared (.zip), or a language file (.json)" ) );
		create->setToolTip( QStringLiteral( "Makes a language from its name and alphabet" ) );
		share_->setToolTip( QStringLiteral( "Writes the selected added language to a file for others to install" ) );
		remove_->setToolTip( QStringLiteral( "Removes the selected added language" ) );
		toolbar->addWidget( install );
		toolbar->addWidget( create );
		toolbar->addStretch( 1 );
		toolbar->addWidget( share_ );
		toolbar->addWidget( remove_ );
		layout->addLayout( toolbar );

		list_->setAccessibleName( QStringLiteral( "Languages" ) );
		list_->setColumnCount( 2 );
		list_->setHeaderLabels( { QStringLiteral( "Language" ), QStringLiteral( "Origin" ) } );
		list_->setRootIsDecorated( false );
		list_->setAlternatingRowColors( true );
		list_->setUniformRowHeights( true );
		list_->setSelectionMode( QAbstractItemView::SingleSelection );
		list_->header()->setSectionResizeMode( 0, QHeaderView::ResizeToContents );
		list_->header()->setStretchLastSection( true );
		layout->addWidget( list_ );

		details_->setWordWrap( true );
		details_->setTextFormat( Qt::PlainText );
		details_->setTextInteractionFlags( Qt::TextSelectableByMouse );
		layout->addWidget( details_ );
		layout->addLayout( form_ );

		connect( install, &QPushButton::clicked, this, [this] {
			const auto files = QFileDialog::getOpenFileNames(
					this,
					QStringLiteral( "Install languages" ),
					QStandardPaths::writableLocation( QStandardPaths::DownloadLocation ),
					QStringLiteral( "Languages (*.zip *.json)" )
			);
			if ( !files.isEmpty() && context_.languages != nullptr )
			{
				context_.languages->install( files );
			}
		} );
		connect( create, &QPushButton::clicked, this, [this] {
			if ( context_.languages != nullptr )
			{
				context_.languages->create();
			}
		} );
		connect( share_, &QPushButton::clicked, this, [this] {
			if ( const auto own = selected(); own && context_.languages != nullptr )
			{
				context_.languages->share( *own );
			}
		} );
		connect( remove_, &QPushButton::clicked, this, [this] {
			if ( const auto own = selected(); own && context_.languages != nullptr )
			{
				context_.languages->remove( *own );
			}
		} );
		connect( list_, &QTreeWidget::itemChanged, this, [this]( QTreeWidgetItem* item, int column ) {
			if ( column == 0 )
			{
				ticked( item );
			}
		} );
		connect( list_, &QTreeWidget::currentItemChanged, this, [this] { showSelected(); } );
		rebuild();
	}

	void LanguageGroup::rebuild()
	{
		const QSignalBlocker blocker( list_ );
		const QString        before = list_->currentItem() != nullptr ? list_->currentItem()->text( 0 ) : QString();
		list_->clear();
		const auto own = lang::ownLanguages();
		const auto row = [this]( const QString& name, const QString& origin, qsizetype file ) {
			auto* item = new QTreeWidgetItem( list_, { name, origin } );
			item->setData( 0, own_role, static_cast<int>( file ) );
			item->setToolTip( 1, plain( origin ) );
			// Room for the tick, which Qt leaves out of its own measure.
			item->setSizeHint( 0, { fontMetrics().horizontalAdvance( name ) + 48, fontMetrics().height() + 8 } );
			return item;
		};
		for ( const lang::Language* language : lang::languages() )
		{
			const auto file   = std::ranges::find_if( own, [&]( const lang::OwnLanguage& mine ) { return mine.problem.empty() && mine.code == language->code(); } );
			QString    origin = QStringLiteral( "Built in" );
			if ( file != own.end() )
			{
				origin = lang::writtenInCode( language->code() ) ? QStringLiteral( "Built in, with other dictionaries offered" )
				       : lang::builtIn( language->code() )       ? QStringLiteral( "Added, in place of the built-in one" )
				                                                 : QStringLiteral( "Added" );
			}
			auto* item = row( qs( language->name() ), origin, file != own.end() ? file - own.begin() : -1 );
			item->setData( 0, code_role, qs( language->code() ) );
			item->setCheckState( 0, Qt::Checked );
		}
		for ( const lang::OwnLanguage& mine : own )
		{
			if ( !mine.problem.empty() )
			{
				auto* item = row( qs( mine.file.filename().string() ), QStringLiteral( "Not used: %1" ).arg( qs( mine.problem ) ), &mine - own.data() );
				item->setForeground( 0, palette().color( QPalette::Disabled, QPalette::Text ) );
			}
		}
		// Every language in sight, up to a dozen; the page scrolls, so the list should not have to.
		const int rows = std::min( list_->topLevelItemCount(), 12 );
		list_->setFixedHeight( list_->header()->sizeHint().height() + rows * std::max( list_->sizeHintForRow( 0 ), 1 ) + 2 * list_->frameWidth() + 10 );
		for ( int i = 0; i < list_->topLevelItemCount(); ++i )
		{
			if ( list_->topLevelItem( i )->text( 0 ) == before )
			{
				list_->setCurrentItem( list_->topLevelItem( i ) );
			}
		}
		refresh();
		showSelected();
	}

	void LanguageGroup::refresh()
	{
		const QSignalBlocker blocker( list_ );
		const auto           enabled = lang::enabledLanguages( context_.settings->config().disabled_languages );
		for ( int i = 0; i < list_->topLevelItemCount(); ++i )
		{
			auto* item = list_->topLevelItem( i );
			if ( const auto code = item->data( 0, code_role ).toString(); !code.isEmpty() )
			{
				item->setCheckState( 0, std::ranges::contains( enabled, ss( code ), &lang::Language::code ) ? Qt::Checked : Qt::Unchecked );
			}
		}
	}

	void LanguageGroup::ticked( QTreeWidgetItem* item )
	{
		const std::string code = ss( item->data( 0, code_role ).toString() );
		if ( code.empty() )
		{
			return;
		}
		auto& disabled = context_.settings->config().disabled_languages;
		std::erase( disabled, code );
		if ( item->checkState( 0 ) != Qt::Checked )
		{
			// The last one stays on.
			if ( lang::enabledLanguages( disabled ).size() == 1 )
			{
				refresh();
				return;
			}
			disabled.push_back( code );
		}
		toggled_();
	}

	std::optional<lang::OwnLanguage> LanguageGroup::selected() const
	{
		const auto  own  = lang::ownLanguages();
		const auto* item = list_->currentItem();
		const int   file = item != nullptr ? item->data( 0, own_role ).toInt() : -1;
		return file >= 0 && std::cmp_less( file, own.size() ) ? std::optional( own[static_cast<std::size_t>( file )] ) : std::nullopt;
	}

	void LanguageGroup::showSelected()
	{
		const auto own = selected();
		share_->setEnabled( own && own->problem.empty() );
		remove_->setEnabled( own.has_value() );
		details_->setVisible( own.has_value() );
		if ( !own )
		{
			return;
		}
		QStringList lines;
		if ( !own->problem.empty() )
		{
			lines << QStringLiteral( "This file is not used: %1." ).arg( qs( own->problem ) );
		}
		QStringList about;
		if ( !own->version.empty() )
		{
			about << QStringLiteral( "Version %1" ).arg( qs( own->version ) );
		}
		if ( !own->author.empty() )
		{
			about << QStringLiteral( "by %1" ).arg( qs( own->author ) );
		}
		if ( !about.isEmpty() )
		{
			lines << about.join( u' ' );
		}
		if ( !own->homepage.empty() )
		{
			lines << qs( own->homepage );
		}
		lines << QStringLiteral( "File: %1" ).arg( QDir::toNativeSeparators( qs( own->file.string() ) ) );
		details_->setText( lines.join( u'\n' ) );
	}

} // namespace lexiglance::gui
