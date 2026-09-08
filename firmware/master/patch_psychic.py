"""PsychicHttp upstream bug fix.

MultipartProcessor.cpp writes `request` inside its ENABLE_ASYNC block where it
means `_request`, so the library does not compile with that flag. Present in
every version from 2.1.1 to 3.1.2, unnoticed because the flag is off by
default.

The flag is required here: web_server.cpp handlers block waiting for an rs-485
reply, and without a thread per request the dashboard freezes during a long
sms or AT command.

.pio/libdeps is gitignored, so the patch has to be reapplied on every clean
build. Delete this file if upstream ever fixes it.
"""

import glob
import os

Import("env")  # noqa: F821

BROKEN = "httpd_sess_update_lru_counter(request->server()->server, request->client()->socket());"
FIXED = "httpd_sess_update_lru_counter(_request->server()->server, _request->client()->socket());"

pattern = os.path.join(
    env.subst("$PROJECT_LIBDEPS_DIR"), "*", "PsychicHttp", "src", "MultipartProcessor.cpp"  # noqa: F821
)

for path in glob.glob(pattern):
    with open(path, "r", encoding="utf-8") as fh:
        source = fh.read()

    if BROKEN not in source:
        continue  # already patched, or upstream fixed it

    with open(path, "w", encoding="utf-8") as fh:
        fh.write(source.replace(BROKEN, FIXED))

    print("PsychicHttp patched: %s" % path)
