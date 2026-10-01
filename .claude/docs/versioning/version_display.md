# Version Display

Every displayed version names ONE component ([`release_versioning.md`](release_versioning.md)).
There is no project version to show, so a surface that shows a version must be clear about which
component it is showing: the client's menu footer shows the CLIENT release, a server log banner
shows the SERVER release, and the databases report the SQL release.

The build half is shared, so `Build 41279+37580` needs no component label.

## Canonical Formats

### DEV

```text
0.0.1-alpha:DEV.41279+37580
1.5.0:DEV.41279+37580
```

### TEST

```text
0.6.0-beta:TEST.19342+58121
1.5.0:TEST.41279+37580
```

### Production

```text
0.9.0-beta:41279+37580
1.5.0:41279+37580
```

Production intentionally omits `PROD`.

Environment-specific requirements are defined in:

- [`environment_dev.md`](environment_dev.md)
- [`environment_test.md`](environment_test.md)
- [`environment_prod.md`](environment_prod.md)

## Player-Facing Display

Normal players should primarily see:

```text
Version 1.5.0
```

The exact Build ID may appear in:

- Settings
- About
- diagnostics
- crash reports
- support information
- main-menu footer

Example, as the client shows it:

```text
Version 1.5.0
Build 41279+37580
```

Where two components appear together, label them:

```text
client 0.0.1-alpha:DEV.41279+37580
database release 0.0.2-alpha
```

DEV and TEST builds should expose their environment so they cannot be confused with Production.
