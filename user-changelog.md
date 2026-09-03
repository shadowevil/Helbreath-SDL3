## The game, the servers and the databases now version themselves separately, and every build says exactly what it is

**Added**
- The main menu now shows the version in its bottom corner, so a build still in development can never be mistaken for a finished one. It sits in the true corner of the window at any resolution or shape, not the corner of the game's picture.
- Crash reports now record which build produced them, so a report can be traced back to the exact source it came from.
- The databases now keep a record of every change ever made to them, including which release each change belongs to and when it was applied.

**Changed**
- The three parts of the game - the client you play, the servers you connect to, and the databases behind them - now carry their own separate version numbers, because they change at different times and for different reasons.
- All three have been set back to the starting version, 0.0.1-alpha.
- The version each part reports now also names the exact source it was built from; that source code is worked out automatically at every build, while the release number itself is still chosen by hand and never moves on its own.

Summary: The client, the servers and the databases are now versioned independently and all start again from 0.0.1-alpha, with every build naming the exact source behind it. The databases also keep a full record of the changes applied to them. (2026-09-03)
