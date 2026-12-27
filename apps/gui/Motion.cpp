#include "Motion.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPointingDevice>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <optional>
#include <utility>

#ifdef Q_OS_WIN
	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#include <windows.h>
#elifdef Q_OS_MACOS
	#include <objc/message.h>
	#include <objc/runtime.h>
#else
	#include <QDBusArgument>
	#include <QDBusConnection>
	#include <QDBusMessage>
	#include <QDBusPendingCallWatcher>
	#include <QDBusPendingReply>
#endif

namespace lexiglance::gui::motion
{

	namespace
	{

		constexpr int slide_time = 180;
		constexpr int fade_time  = 140;
		constexpr int hover_time = 120;
		constexpr int glide_time = 160;

		std::optional<bool>& forced()
		{
			static std::optional<bool> on;
			return on;
		}

#if !defined( Q_OS_WIN ) && !defined( Q_OS_MACOS )
		bool& reduced()
		{
			static bool less = false;
			return less;
		}

		// GNOME's setting (which the GTK portal has on other desktops too), Plasma's, and the one that is to replace both.
		void askDesktop()
		{
			auto call = QDBusMessage::createMethodCall( QStringLiteral( "org.freedesktop.portal.Desktop" ), QStringLiteral( "/org/freedesktop/portal/desktop" ), QStringLiteral( "org.freedesktop.portal.Settings" ), QStringLiteral( "ReadAll" ) );
			call << QStringList{ QStringLiteral( "org.freedesktop.appearance" ), QStringLiteral( "org.gnome.desktop.interface" ), QStringLiteral( "org.kde.kdeglobals.KDE" ) };
			auto* answer = new QDBusPendingCallWatcher( QDBusConnection::sessionBus().asyncCall( call ), qApp );
			QObject::connect( answer, &QDBusPendingCallWatcher::finished, answer, [answer] {
				answer->deleteLater();
				if ( answer->isError() )
				{
					return;
				}
				const auto    settings = qdbus_cast<QMap<QString, QVariantMap>>( answer->reply().arguments().value( 0 ) );
				const QString factor   = settings[QStringLiteral( "org.kde.kdeglobals.KDE" )].value( QStringLiteral( "AnimationDurationFactor" ), 1 ).toString();
				reduced()              = settings[QStringLiteral( "org.freedesktop.appearance" )].value( QStringLiteral( "reduced-motion" ) ).toUInt() == 1 ||
				                         !settings[QStringLiteral( "org.gnome.desktop.interface" )].value( QStringLiteral( "enable-animations" ), true ).toBool() || factor.toDouble() == 0;
			} );
		}
#endif

		// The picture of what was there, going out over the picture of what is there now.
		class Fade final : public QWidget
		{
		public:
			Fade( QWidget* area, QPixmap before, int travel ) :
				QWidget( area ),
				before_( std::move( before ) ),
				travel_( travel )
			{
				setObjectName( name() );
				setAttribute( Qt::WA_TransparentForMouseEvents );
				setAttribute( Qt::WA_OpaquePaintEvent );
				setGeometry( area->rect() );
				area->installEventFilter( this );
				run_.setDuration( travel != 0 ? slide_time : fade_time );
				run_.setEasingCurve( QEasingCurve::OutCubic );
				run_.setStartValue( 0.0 );
				run_.setEndValue( 1.0 );
				connect( &run_, &QVariantAnimation::valueChanged, this, qOverload<>( &QWidget::update ) );
				connect( &run_, &QVariantAnimation::finished, this, &QObject::deleteLater );
				show();
				raise();
				// A frame later what the daemon answered at once is on the page. A page shown for the first time takes long to draw, so the clock starts after it.
				QTimer::singleShot( 16, this, [this] {
					hide();
					after_ = parentWidget()->grab();
					show();
					raise();
					run_.start();
				} );
			}

			static QString name()
			{
				return QStringLiteral( "fade" );
			}

			bool eventFilter( QObject* watched, QEvent* event ) override
			{
				if ( event->type() == QEvent::Resize )
				{
					hide();
					run_.stop();
					deleteLater();
				}
				return QWidget::eventFilter( watched, event );
			}

		protected:
			void paintEvent( QPaintEvent* /*event*/ ) override
			{
				const double done = run_.currentValue().toDouble();
				QPainter     painter( this );
				painter.fillRect( rect(), palette().window() );
				painter.drawPixmap( QPointF( 0, travel_ * ( 1 - done ) ), after_ );
				painter.setOpacity( 1 - done );
				painter.drawPixmap( QPointF( 0, -travel_ * done ), before_ );
			}

		private:
			QPixmap           before_;
			QPixmap           after_;
			int               travel_;
			QVariantAnimation run_;
		};

		QVariantAnimation* glideOf( QScrollBar* bar )
		{
			return bar->findChild<QVariantAnimation*>( QString(), Qt::FindDirectChildrenOnly );
		}

		void glide( QScrollBar* bar, double target )
		{
			auto* run = glideOf( bar );
			if ( run == nullptr )
			{
				run = new QVariantAnimation( bar );
				run->setDuration( glide_time );
				run->setEasingCurve( QEasingCurve::OutCubic );
				QObject::connect( run, &QVariantAnimation::valueChanged, bar, [bar]( const QVariant& value ) { bar->setValue( qRound( value.toDouble() ) ); } );
				// Moved by something else meanwhile, such as a key or the pointer: that is where it stays.
				QObject::connect( bar, &QScrollBar::valueChanged, run, [run]( int value ) {
					if ( value != qRound( run->currentValue().toDouble() ) )
					{
						run->stop();
					}
				} );
			}
			run->stop();
			run->setStartValue( static_cast<double>( bar->value() ) );
			run->setEndValue( target );
			run->start();
		}

		class WheelGlide final : public QObject
		{
		public:
			using QObject::QObject;

			bool eventFilter( QObject* watched, QEvent* event ) override
			{
				// Every scroll area hands its wheel to its scroll bar.
				auto* bar = event->type() == QEvent::Wheel ? qobject_cast<QScrollBar*>( watched ) : nullptr;
				// One that counts lines or rows cannot stand between two of them.
				const auto* wheel = dynamic_cast<QWheelEvent*>( event );
				if ( bar == nullptr || wheel == nullptr || bar->orientation() != Qt::Vertical || bar->singleStep() <= 1 || !enabled() )
				{
					return false;
				}
				auto*      run     = glideOf( bar );
				const bool gliding = run != nullptr && run->state() == QAbstractAnimation::Running;
				const int  angle   = wheel->angleDelta().y();
				// Touchpads and finer wheels move the page by themselves as smoothly as the finger does.
				const bool notches = angle != 0 && angle % 120 == 0 && wheel->phase() == Qt::NoScrollPhase && wheel->pointingDevice()->type() != QInputDevice::DeviceType::TouchPad;
				if ( wheel->modifiers() != Qt::NoModifier || !( notches || gliding ) )
				{
					if ( gliding )
					{
						run->setCurrentTime( run->duration() );
					}
					return false;
				}
				const double heading_for = gliding ? run->endValue().toDouble() : bar->value();
				const double target      = wheelTarget( heading_for, angle, QApplication::wheelScrollLines() * bar->singleStep(), bar->minimum(), bar->maximum() );
				if ( target != heading_for )
				{
					glide( bar, target );
				}
				// At its end already, it leaves the wheel to what is around it.
				event->setAccepted( target != heading_for );
				return true;
			}
		};

	} // namespace

	bool enabled()
	{
		if ( const std::optional<bool> on = forced(); on )
		{
			return *on;
		}
		if ( QGuiApplication::platformName() == QStringLiteral( "offscreen" ) )
		{
			return false;
		}
#ifdef Q_OS_WIN
		BOOL on = TRUE;
		return SystemParametersInfoW( SPI_GETCLIENTAREAANIMATION, 0, &on, 0 ) == FALSE || on != FALSE;
#elifdef Q_OS_MACOS
		id workspace = reinterpret_cast<id ( * )( Class, SEL )>( objc_msgSend )( objc_getClass( "NSWorkspace" ), sel_registerName( "sharedWorkspace" ) );
		return !reinterpret_cast<bool ( * )( id, SEL )>( objc_msgSend )( workspace, sel_registerName( "accessibilityDisplayShouldReduceMotion" ) );
#else
		return !reduced();
#endif
	}

	void setEnabled( bool on )
	{
		forced() = on;
	}

	void install( QObject* owner )
	{
		qApp->installEventFilter( new WheelGlide( owner ) );
#if !defined( Q_OS_WIN ) && !defined( Q_OS_MACOS )
		askDesktop();
		// Back from the desktop's settings.
		QObject::connect( qApp, &QGuiApplication::applicationStateChanged, owner, []( Qt::ApplicationState state ) {
			if ( state == Qt::ApplicationActive )
			{
				askDesktop();
			}
		} );
#endif
	}

	QPixmap picture( QWidget* area )
	{
		return enabled() && area->isVisible() && !area->window()->isMinimized() ? area->grab() : QPixmap();
	}

	void crossFade( QWidget* area, const QPixmap& before, int travel )
	{
		delete area->findChild<QWidget*>( Fade::name(), Qt::FindDirectChildrenOnly );
		if ( !before.isNull() )
		{
			new Fade( area, before, travel );
		}
	}

	void reveal( QScrollArea* area, QWidget* widget )
	{
		QScrollBar* bar  = area->verticalScrollBar();
		const int   from = bar->value();
		area->ensureWidgetVisible( widget );
		if ( const int to = bar->value(); to != from && enabled() && area->isVisible() )
		{
			bar->setValue( from );
			glide( bar, to );
		}
	}

	double wheelTarget( double heading_for, int angle, int notch, int minimum, int maximum )
	{
		return std::clamp( heading_for - ( angle / 120.0 * notch ), static_cast<double>( minimum ), static_cast<double>( maximum ) );
	}

	Navigation::Navigation()
	{
		slide_.setDuration( slide_time );
		slide_.setEasingCurve( QEasingCurve::OutCubic );
		slide_.setStartValue( 0.0 );
		slide_.setEndValue( 1.0 );
		connect( &slide_, &QVariantAnimation::valueChanged, viewport(), qOverload<>( &QWidget::update ) );
		setMouseTracking( true );
	}

	void Navigation::paintEvent( QPaintEvent* event )
	{
		{
			QPainter painter( viewport() );
			painter.setRenderHint( QPainter::Antialiasing );
			painter.setPen( Qt::NoPen );
			const auto fill = [&]( const QRectF& row, double strength ) {
				QColor colour = palette().color( QPalette::Text );
				colour.setAlphaF( static_cast<float>( strength ) );
				painter.setBrush( colour );
				painter.drawRoundedRect( row, 7, 7 );
			};
			for ( auto hover = hovers_.cbegin(); hover != hovers_.cend(); ++hover )
			{
				if ( hover.key() != currentRow() )
				{
					fill( visualRect( model()->index( hover.key(), 0 ) ), 0.05 * hover.value()->currentValue().toDouble() );
				}
			}
			if ( QRectF row = visualRect( currentIndex() ); !row.isEmpty() )
			{
				const double done = slide_.state() == QAbstractAnimation::Running ? slide_.currentValue().toDouble() : 1.0;
				shown_            = from_ + ( ( row.top() - from_ ) * done );
				row.moveTop( shown_ );
				fill( row, 0.09 );
				const QColor accent = palette().color( QPalette::Highlight );
				painter.setBrush( accent );
				painter.drawRoundedRect( QRectF( isRightToLeft() ? row.right() - 3 : row.left(), row.center().y() - 9, 3, 18 ), 1.5, 1.5 );
				if ( keyboard_ && hasFocus() )
				{
					painter.setPen( QPen( accent, 1.5 ) );
					painter.setBrush( Qt::NoBrush );
					painter.drawRoundedRect( row.adjusted( 0.75, 0.75, -0.75, -0.75 ), 7, 7 );
				}
			}
		}
		QListWidget::paintEvent( event );
	}

	bool Navigation::viewportEvent( QEvent* event )
	{
		if ( event->type() == QEvent::MouseMove )
		{
			if ( const auto* moved = dynamic_cast<QMouseEvent*>( event ); moved != nullptr )
			{
				hover( indexAt( moved->position().toPoint() ).row() );
			}
		}
		else if ( event->type() == QEvent::Leave )
		{
			hover( -1 );
		}
		return QListWidget::viewportEvent( event );
	}

	void Navigation::hover( int row )
	{
		if ( row == hovered_ )
		{
			return;
		}
		const auto fade = [this]( int which, QAbstractAnimation::Direction direction ) {
			if ( which < 0 )
			{
				return;
			}
			auto*& run = hovers_[which];
			if ( run == nullptr )
			{
				run = new QVariantAnimation( this );
				run->setStartValue( 0.0 );
				run->setEndValue( 1.0 );
				connect( run, &QVariantAnimation::valueChanged, viewport(), qOverload<>( &QWidget::update ) );
			}
			run->setDuration( enabled() ? hover_time : 0 );
			// From how far it has come.
			run->setDirection( direction );
			if ( run->state() != QAbstractAnimation::Running )
			{
				run->start();
			}
		};
		fade( hovered_, QAbstractAnimation::Backward );
		fade( row, QAbstractAnimation::Forward );
		hovered_ = row;
	}

	void Navigation::currentChanged( const QModelIndex& current, const QModelIndex& previous )
	{
		QListWidget::currentChanged( current, previous );
		slide_.stop();
		if ( previous.isValid() && isVisible() && enabled() )
		{
			from_ = shown_;
			slide_.start();
		}
		viewport()->update();
	}

	void Navigation::focusInEvent( QFocusEvent* event )
	{
		keyboard_ = event->reason() == Qt::TabFocusReason || event->reason() == Qt::BacktabFocusReason || event->reason() == Qt::ShortcutFocusReason;
		QListWidget::focusInEvent( event );
	}

	void Navigation::keyPressEvent( QKeyEvent* event )
	{
		keyboard_ = true;
		QListWidget::keyPressEvent( event );
		viewport()->update();
	}

	void Navigation::mousePressEvent( QMouseEvent* event )
	{
		keyboard_ = false;
		QListWidget::mousePressEvent( event );
		viewport()->update();
	}

} // namespace lexiglance::gui::motion
