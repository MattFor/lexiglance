#ifndef LEXIGLANCE_DAEMON_ELEVATION_H
#define LEXIGLANCE_DAEMON_ELEVATION_H

#include <lexiglance/core/Error.h>

#include <filesystem>
#include <span>
#include <string>

// Run as administrator (Windows only, Overview -> Startup). While a program that runs as administrator is in front
// (many games and their launchers do), Windows keeps its keys and clicks from programs that do not, so the trigger never
// reaches an ordinary daemon. Turned on, Windows asks once, and a scheduled task is set up that starts the daemon with
// the highest privileges. From then on a daemon started without them (at login, by the settings application) starts that
// task and makes way for the daemon it starts; nothing asks again.
//
// Since nothing asks again, no other program of the user may gain anything by it, though they can change the user's
// files and environment, and send requests to the daemon:
// - The task starts a copy of the daemon and its libraries that only administrators can change (copy()). The approved
//   prompt is all that vouches for what is copied, so an update takes another one.
// - The copy only uses its administrator rights to start itself again without them (startLowered()). What is left is the
//   integrity level, which is what Windows goes by for keys and text: files are written, read and deleted as the user
//   may, wherever a link leads.
// - That daemon is guarded (process::guard()), with an environment of its own.
// - A daemon in any other folder does not keep administrator rights that UAC gave it (main.cpp).
//
// The task's user may start and delete it, but not change what it starts: that takes an administrator.
namespace lexiglance::daemon::elevation
{

	// Whether this process has the rights of the administrators' group.
	[[nodiscard]] bool administrator();

	// Whether it has them while the user's other programs do not, as UAC gives them (not where UAC is off).
	[[nodiscard]] bool raised();

	// This user's account (its SID, "S-1-5-21-..."), which the task runs as.
	[[nodiscard]] std::string userSid();

	// The program this user's task starts; empty when there is no task.
	[[nodiscard]] Result<std::filesystem::path> taskProgram();

	// This user's copy of the daemon, there or not: %ProgramFiles%\Lexiglance as administrator\<account>\lexiglanced.exe.
	[[nodiscard]] std::filesystem::path copy();

	// Whether the copy is one of this program as it is now, not of the version before an update.
	[[nodiscard]] bool copyIsCurrent();

	// Copies this program, the libraries it runs with (but Windows' own) and ONNX Runtime into `folder`, which is there.
	Result<> copyProgram( const std::filesystem::path& folder );

	// Makes the copy() and sets up the task to start it (with --from-task and this program's path), in place of ones
	// there may be. Needs administrator rights, and no daemon running from the copy.
	Result<> install();

	// Deletes the task; there being none is fine too.
	Result<> remove();

	// remove() for a task that starts an outdated copy(): any program could go on starting it, with every fault fixed
	// since. The option stays on, as a note in the user's state folder.
	Result<> retire();

	// Whether the option is on, but its task was retired: a new copy waits to be approved. Not once the copy is gone.
	[[nodiscard]] bool retired();

	// Deletes the note of retire(). Not with administrator rights: other programs can make the folder lead anywhere.
	void forgetRetired();

	// Deletes the copy(), waiting a few seconds for a daemon that is ending. Needs administrator rights when there is one.
	Result<> removeCopy();

	// The environment of the daemon startLowered() starts, as CreateProcess takes it: Windows' own answers, and nothing
	// of what the user's programs can set (PATH, LEXIGLANCE_HOME, OpenSSL's configuration).
	[[nodiscard]] std::wstring environment();

	// Starts this program again at the same integrity level, but without the administrators' group and privileges.
	Result<> startLowered( std::span<const std::string> arguments );

	// Starts the task: its program, as administrator. Windows starts it a moment later.
	Result<> start();

	// Starts a program as the desktop (Explorer) runs, without administrator rights. False when that cannot be done.
	bool startUnelevated( const std::filesystem::path& program, std::span<const std::string> arguments );

} // namespace lexiglance::daemon::elevation

#endif // LEXIGLANCE_DAEMON_ELEVATION_H
