## Chat-command options are -- flags

**Changed**

- Command switches are typed as double-dash flags: /gm --on, /god --off, /teleport --on, /createitem ... --force, /learnspell ... --force. A bare /gm, /god or /teleport still toggles.
- Optional values can be named so their order never matters, such as /learnspell all --force --player Bob or /removeitem Bob --amount 3 sword; they still work in order too.
- The old forms (/gm on, -force) are no longer accepted, and every command's help text shows the new form.

Summary: Command options are typed as --flags, and optional values can be given by name. (2026-10-23)
