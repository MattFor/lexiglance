#include "Icons.h"

#include <QGuiApplication>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>

#include <algorithm>
#include <sstream>

namespace lexiglance::gui
{

	namespace
	{

		// On a grid of 24, with these commands: M and L (move, line: x y), Q (curve: control x y, end x y), Z (close),
		// O (circle: centre x y, radius), A (arc: centre x y, radius, from, sweep in degrees) and R (rounded box: x y, width,
		// height, radius).
		struct Drawing
		{
			const char* lines = "";
			// The word looked at, as the iris in the logo. Circles are filled.
			const char* amber = "";
		};

		constexpr double grid = 24.0;

		Drawing drawing( Icon which )
		{
			switch ( which )
			{
				case Icon::Overview:
					// The eye of docs/brand.
					return { .lines = "M 3 18 L 3 11.6 Q 6.2 6 11.8 6 Q 17.4 6 21 11.4 M 21 6 L 21 12.4 Q 17.8 18 12.2 18 Q 6.6 18 3 12.6", .amber = "O 13.2 11.8 1.8" };
				case Icon::Dictionaries:
					return { .lines = "R 4.5 3.5 15 17 2 M 8.5 3.5 L 8.5 20.5", .amber = "M 12 8.5 L 16 8.5" };
				case Icon::Scanning:
					return { .lines = "M 3.5 8 L 3.5 5.5 Q 3.5 3.5 5.5 3.5 L 8 3.5 M 16 3.5 L 18.5 3.5 Q 20.5 3.5 20.5 5.5 L 20.5 8 M 20.5 16 L 20.5 18.5 Q 20.5 20.5 18.5 20.5 L 16 20.5 M 8 20.5 L 5.5 20.5 Q 3.5 20.5 3.5 18.5 L 3.5 16", .amber = "M 8 12 L 16 12" };
				case Icon::Translation:
					return { .lines = "M 9 13 L 6.5 15.5 L 6.5 13 L 5.5 13 Q 3.5 13 3.5 11 L 3.5 5.5 Q 3.5 3.5 5.5 3.5 L 12.5 3.5 Q 14.5 3.5 14.5 5.5 L 14.5 7 M 11.5 10 L 18.5 10 Q 20.5 10 20.5 12 L 20.5 16 Q 20.5 18 18.5 18 L 17.5 18 L 17.5 20.5 L 15 18 L 11.5 18 Q 9.5 18 9.5 16 L 9.5 12 Q 9.5 10 11.5 10 Z", .amber = "M 13 14 L 17 14" };
				case Icon::Appearance:
					return { .lines = "R 3.5 3.5 13.5 5.5 1.5 M 17 6.2 L 19 6.2 Q 20.5 6.2 20.5 7.7 L 20.5 10.5 Q 20.5 12 19 12 L 12 12 Q 10.5 12 10.5 13.5 L 10.5 15", .amber = "M 10.5 16 L 10.5 20.5" };
				case Icon::Search:
					return { .lines = "O 10.5 10.5 7", .amber = "M 15.8 15.8 L 20.5 20.5" };
				case Icon::Anki:
					return { .lines = "R 8 3.5 12.5 14 2 M 4.5 7 L 4.5 18.5 Q 4.5 20.5 6.5 20.5 L 16.5 20.5", .amber = "M 14.2 7.5 L 14.2 13.5 M 11.2 10.5 L 17.2 10.5" };
				case Icon::Statistics:
					return { .lines = "M 3.5 3.5 L 3.5 18.5 Q 3.5 20.5 5.5 20.5 L 20.5 20.5 M 8.5 16 L 8.5 12.5 M 13 16 L 13 9", .amber = "M 17.5 16 L 17.5 5" };
				case Icon::About:
					return { .lines = "O 12 12 8.5 M 12 11.5 L 12 16.2", .amber = "O 12 8 0.4" };
				case Icon::Developer:
					return { .lines = "M 7.5 7 L 3 12 L 7.5 17 M 16.5 7 L 21 12 L 16.5 17", .amber = "M 13.7 5 L 10.3 19" };
				case Icon::Help:
					return { .lines = "O 12 12 8.5 M 9.4 9.8 Q 9.4 7.3 12 7.3 Q 14.6 7.3 14.6 9.5 Q 14.6 11.2 12 12.2 L 12 13", .amber = "O 12 16.4 0.4" };
				case Icon::Language:
					return { .lines = "O 12 12 8.5 M 12 3.5 Q 7.5 7.5 7.5 12 Q 7.5 16.5 12 20.5 Q 16.5 16.5 16.5 12 Q 16.5 7.5 12 3.5 M 3.5 12 L 20.5 12" };
				case Icon::Download:
					return { .lines = "M 12 3.5 L 12 15 M 7 10.2 L 12 15.2 L 17 10.2 M 4.5 20.5 L 19.5 20.5" };
				case Icon::Open:
					return { .lines = "M 3.5 17.5 L 3.5 6.5 Q 3.5 4.5 5.5 4.5 L 9 4.5 L 11.5 7.5 L 18.5 7.5 Q 20.5 7.5 20.5 9.5 L 20.5 17.5 Q 20.5 19.5 18.5 19.5 L 5.5 19.5 Q 3.5 19.5 3.5 17.5 Z" };
				case Icon::Share:
					return { .lines = "M 12 15 L 12 3.5 M 7.5 8 L 12 3.5 L 16.5 8 M 7 11.5 L 5 11.5 L 5 20.5 L 19 20.5 L 19 11.5 L 17 11.5" };
				case Icon::Remove:
					return { .lines = "M 4 6.5 L 20 6.5 M 9 6.5 L 9 3.5 L 15 3.5 L 15 6.5 M 6 6.5 L 6.8 18.7 Q 6.9 20.5 8.7 20.5 L 15.3 20.5 Q 17.1 20.5 17.2 18.7 L 18 6.5 M 10 10.5 L 10 16.5 M 14 10.5 L 14 16.5" };
				case Icon::Refresh:
					return { .lines = "A 12 12 8 -20 -295 M 19.5 3.5 L 19.5 8.2 L 14.8 8.2" };
				case Icon::Sort:
					return { .lines = "M 3.5 5.5 L 13 5.5 M 3.5 12 L 11 12 M 3.5 18.5 L 9 18.5 M 17 5 L 17 19 M 13.5 15.5 L 17 19 L 20.5 15.5" };
				case Icon::Up:
					return { .lines = "M 12 20 L 12 4 M 5.5 10.5 L 12 4 L 18.5 10.5" };
				case Icon::Down:
					return { .lines = "M 12 4 L 12 20 M 5.5 13.5 L 12 20 L 18.5 13.5" };
				case Icon::Connect:
					return { .lines = "M 8.5 3.5 L 8.5 8 M 15.5 3.5 L 15.5 8 M 5.5 8 L 18.5 8 M 6.5 8 L 6.5 10.5 Q 6.5 15.5 12 15.5 Q 17.5 15.5 17.5 10.5 L 17.5 8 M 12 15.5 L 12 20.5" };
				case Icon::Sound:
					return { .lines = "M 3.5 9.5 L 7 9.5 L 11.5 5 L 11.5 19 L 7 14.5 L 3.5 14.5 Z M 15 9 Q 17 12 15 15 M 17.8 6.2 Q 21.8 12 17.8 17.8" };
				case Icon::Record:
					return { .lines = "O 12 12 8.5", .amber = "O 12 12 2.4" };
			}
			return { .lines = "" };
		}

		QPainterPath drawn( const char* text )
		{
			QPainterPath       path;
			std::istringstream in( text );
			const auto         number = [&in] {
				double value = 0;
				in >> value;
				return value;
			};
			const auto point = [&number] {
				const double x = number();
				return QPointF( x, number() );
			};
			for ( char command = 0; in >> command; )
			{
				const QPointF at = command == 'Z' ? QPointF() : point();
				switch ( command )
				{
					case 'M':
						path.moveTo( at );
						break;
					case 'L':
						path.lineTo( at );
						break;
					case 'Q':
						path.quadTo( at, point() );
						break;
					case 'O':
					{
						const double radius = number();
						path.addEllipse( at, radius, radius );
						break;
					}
					case 'A':
					{
						const double radius = number();
						const QRectF circle( at.x() - radius, at.y() - radius, 2 * radius, 2 * radius );
						const double from = number();
						path.arcMoveTo( circle, from );
						path.arcTo( circle, from, number() );
						break;
					}
					case 'R':
					{
						const QPointF size   = point();
						const double  radius = number();
						path.addRoundedRect( QRectF( at, QSizeF( size.x(), size.y() ) ), radius, radius );
						break;
					}
					default:
						path.closeSubpath();
				}
			}
			return path;
		}

		class Engine final : public QIconEngine
		{
		public:
			Engine( Icon which, const QColor& colour ) :
				lines_( drawn( drawing( which ).lines ) ),
				amber_( drawn( drawing( which ).amber ) ),
				colour_( colour )
			{
			}

			void paint( QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State /*state*/ ) override
			{
				const bool     enabled = mode != QIcon::Disabled;
				const QPalette palette = QGuiApplication::palette();
				const QColor   colour  = enabled && colour_.isValid() ? colour_ : palette.color( enabled ? QPalette::Active : QPalette::Disabled, QPalette::ButtonText );
				const double   side    = std::min( rect.width(), rect.height() );
				const double   scale   = side / grid;
				painter->save();
				painter->setRenderHint( QPainter::Antialiasing );
				painter->translate( rect.x() + ( ( rect.width() - side ) / 2 ), rect.y() + ( ( rect.height() - side ) / 2 ) );
				painter->scale( scale, scale );
				// Never thinner than a pixel and a quarter, which small icons need to stay readable.
				QPen pen( colour, std::max( 1.75, 1.25 / scale ), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin );
				painter->strokePath( lines_, pen );
				if ( enabled && !colour_.isValid() )
				{
					// A shade deeper on a light window, where the logo's own is too pale.
					pen.setColor( palette.color( QPalette::Window ).lightness() < 128 ? QColor( 0xF5, 0xA5, 0x24 ) : QColor( 0xE0, 0x8A, 0x00 ) );
				}
				painter->setPen( pen );
				painter->setBrush( pen.color() );
				painter->drawPath( amber_ );
				painter->restore();
			}

			// The base class's would start from pixels nobody cleared.
			QPixmap pixmap( const QSize& size, QIcon::Mode mode, QIcon::State state ) override
			{
				QPixmap pixmap( size );
				pixmap.fill( Qt::transparent );
				QPainter painter( &pixmap );
				paint( &painter, pixmap.rect(), mode, state );
				return pixmap;
			}

			[[nodiscard]] QIconEngine* clone() const override
			{
				return new Engine( *this );
			}

		private:
			QPainterPath lines_;
			QPainterPath amber_;
			QColor       colour_;
		};

		// Drawn each time, so it follows the palette, which a picture in a QLabel does not.
		class IconLabel final : public QWidget
		{
		public:
			IconLabel( Icon which, int size ) :
				icon_( icon( which ) )
			{
				setFixedSize( size, size );
			}

		protected:
			void paintEvent( QPaintEvent* /*event*/ ) override
			{
				QPainter painter( this );
				icon_.paint( &painter, rect() );
			}

		private:
			QIcon icon_;
		};

	} // namespace

	QIcon icon( Icon which, const QColor& colour )
	{
		return QIcon( new Engine( which, colour ) );
	}

	QWidget* iconLabel( Icon which, int size )
	{
		return new IconLabel( which, size );
	}

} // namespace lexiglance::gui
