#include "Settings.h"

#include "Common.h"
#include "DaemonClient.h"

#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <string_view>

namespace lexiglance::gui
{

	std::string exportedSettings( config::Config config )
	{
		config.dictionaries.clear();
		config.anki.key.clear();
		config.translation.server.key.clear();
		return config.toJson( true );
	}

	config::Config importedSettings( config::Config imported, const config::Config& here )
	{
		imported.dictionaries = here.dictionaries;
		imported.paused       = here.paused;
		imported.developer    = here.developer;
		// A key goes only where it went before, never to an address the file brings.
		if ( imported.anki.key.empty() && imported.anki.url == here.anki.url )
		{
			imported.anki.key = here.anki.key;
		}
		if ( imported.translation.server.key.empty() && imported.translation.server.url == here.translation.server.url )
		{
			imported.translation.server.key = here.translation.server.key;
		}
		return imported;
	}

	QStringList importSummary( std::vector<config::Change> changed )
	{
		// Settings that decide whether and where text is sent, by the start of their names.
		static constexpr std::array<std::string_view, 3> sending{
			"anki.",
			"audio.",
			"translation.",
		};
		constexpr std::size_t listed = 15;

		const auto others = std::ranges::stable_partition( changed, []( const config::Change& change ) { return std::ranges::any_of( sending, [&]( std::string_view start ) { return change.setting.starts_with( start ); } ); } );
		const auto value  = []( const std::string& json, bool whole ) {
			const QString text = json.empty() ? QStringLiteral( "none" ) : qs( json );
			return whole || text.size() <= 40 ? text : text.left( 39 ) + QStringLiteral( "…" );
		};
		QStringList lines;
		for ( auto it = changed.begin(); it != changed.end(); ++it )
		{
			const bool whole = it < others.begin();
			if ( !whole && static_cast<std::size_t>( it - others.begin() ) == listed )
			{
				lines << QStringLiteral( "and %1 more" ).arg( changed.end() - it );
				break;
			}
			// The names in a file are its maker's too, line breaks included. A label cuts off a word wider than itself, so
			// long ones get places to break.
			static const QRegularExpression word( QStringLiteral( "(\\S{40})" ) );
			lines << QStringLiteral( "%1: %2 → %3" ).arg( qs( it->setting ), value( it->before, whole ), value( it->after, whole ) ).simplified().replace( word, QStringLiteral( "\\1\u200b" ) );
		}
		return lines;
	}

	Settings::Settings( DaemonClient& client ) :
		client_( &client ),
		timer_( std::make_unique<QTimer>() )
	{
		timer_->setSingleShot( true );
		timer_->setInterval( 350 );
		QObject::connect( timer_.get(), &QTimer::timeout, [this] { push(); } );

		client.onConnection( [this]( bool connected ) {
			if ( connected )
			{
				load();
			}
		} );
		client.onEvent( [this]( std::string_view name, const json::Value& params ) {
			// Pausing is the daemon's state (scan.pause), not a local edit: a push must never carry a stale one back.
			if ( name == "status.changed" && params["paused"].isBool() )
			{
				config_.paused = params["paused"].asBool();
			}
			// Our own pushes come back as config.changed; only reload for changes made elsewhere.
			if ( ( name == "config.changed" || name == "dictionaries.changed" ) && std::chrono::steady_clock::now() - pushed_at_ > std::chrono::milliseconds( 1500 ) )
			{
				load();
			}
		} );
	}

	void Settings::load()
	{
		client_->call( "config.get", "{}", [this]( const json::Value* result, const QString& ) {
			if ( result == nullptr )
			{
				return;
			}
			if ( auto parsed = config::Config::fromJson( ( *result )["config"] ) )
			{
				// Local edits from setup (or a page) that committed before the first load must not be wiped.
				if ( !pending_ )
				{
					config_ = std::move( *parsed );
				}
				loaded_ = true;
				for ( const auto& handler : handlers_ )
				{
					handler();
				}
				if ( pending_ )
				{
					timer_->start();
				}
			}
		} );
	}

	void Settings::commit()
	{
		pending_ = true;
		if ( loaded_ )
		{
			timer_->start();
		}
	}

	void Settings::replace( config::Config config )
	{
		config_ = std::move( config );
		for ( const auto& handler : handlers_ )
		{
			handler();
		}
		commit();
	}

	void Settings::push()
	{
		// Stays pending: load() keeps the edit on reconnect and pushes it then.
		if ( !client_->connected() )
		{
			return;
		}
		pushed_at_ = std::chrono::steady_clock::now();
		pending_   = false;
		client_->call( "config.set", "{\"config\":" + config_.toJson( false ) + "}" );
	}

} // namespace lexiglance::gui
