# Fix midware include paths after directory split
# Rules per subdirectory of midware/
import os

base = r'D:/ai/ai/memoc/src/midware'

# Returns: list of (old, new) replacements for a file in `subdir`
def rules_for(subdir):
    # subdir is the immediate parent dir name under midware/
    name = os.path.basename(subdir)
    r = []

    # All: midware.h → midware.h (same dir only for _util/)
    if name == '_util':
        r.append(('#include "../midware/midware.h"', '#include "midware.h"'))
        r.append(('#include "../midware/agent_config.h"', '#include "../config/agent_config.h"'))
        r.append(('#include "../midware/midware_internal.h"', '#include "midware_internal.h"'))

    # exec/
    elif name == 'exec':
        r.append(('#include "../midware/midware.h"', '#include "../_util/midware.h"'))
        r.append(('#include "../midware/midware_internal.h"', '#include "../_util/midware_internal.h"'))
        r.append(('#include "../midware/text_truncate.h"', '#include "../_util/text_truncate.h"'))

    # history/
    elif name == 'history':
        r.append(('#include "../midware/midware.h"', '#include "../_util/midware.h"'))

    # old/
    elif name == 'old':
        r.append(('#include "../midware/midware.h"', '#include "../_util/midware.h"'))
        r.append(('#include "../midware/session_store.h"', '#include "../config/session_store.h"'))

    # config/  — self-references use bare name, midware.h/midware_internal.h go to _util
    elif name == 'config':
        r.append(('#include "../midware/agent_config.h"', '#include "agent_config.h"'))
        r.append(('#include "../midware/agent_config_internal.h"', '#include "agent_config_internal.h"'))
        r.append(('#include "../midware/registry_store.h"', '#include "registry_store.h"'))
        r.append(('#include "../midware/provider_store.h"', '#include "provider_store.h"'))
        r.append(('#include "../midware/session_store.h"', '#include "session_store.h"'))
        r.append(('#include "../midware/midware.h"', '#include "../_util/midware.h"'))
        r.append(('#include "../midware/midware_internal.h"', '#include "../_util/midware_internal.h"'))
        r.append(('#include "../midware/history_io.h"', '#include "../history/history_io.h"'))
        r.append(('#include "../midware/ui_config.h"', '#include "ui_config.h"'))

    # planner/
    elif name == 'planner':
        r.append(('#include "../midware/midware_internal.h"', '#include "../_util/midware_internal.h"'))
        r.append(('#include "../midware/text_truncate.h"', '#include "../_util/text_truncate.h"'))
        r.append(('#include "../midware/registry_store.h"', '#include "../config/registry_store.h"'))
        r.append(('#include "../midware/session_store.h"', '#include "../config/session_store.h"'))

    # chat/
    elif name == 'chat':
        r.append(('#include "../midware/midware.h"', '#include "../_util/midware.h"'))
        r.append(('#include "../midware/midware_internal.h"', '#include "../_util/midware_internal.h"'))
        r.append(('#include "../midware/agent_config.h"', '#include "../config/agent_config.h"'))
        r.append(('#include "../midware/http_events.h"', '#include "../http/http_events.h"'))
        r.append(('#include "../midware/session_store.h"', '#include "../config/session_store.h"'))
        r.append(('#include "../midware/text_truncate.h"', '#include "../_util/text_truncate.h"'))
        r.append(('#include "../midware/planner_sink.h"', '#include "../planner/planner_sink.h"'))
        r.append(('#include "../midware/provider_store.h"', '#include "../config/provider_store.h"'))
        r.append(('#include "../midware/registry_store.h"', '#include "../config/registry_store.h"'))

    # project/
    elif name == 'project':
        r.append(('#include "../midware/midware_internal.h"', '#include "../_util/midware_internal.h"'))
        r.append(('#include "../midware/agent_config.h"', '#include "../config/agent_config.h"'))
        r.append(('#include "../midware/text_truncate.h"', '#include "../_util/text_truncate.h"'))
        r.append(('#include "../midware/ui_config.h"', '#include "../config/ui_config.h"'))
        r.append(('#include "../midware/desktop_shell.h"', '#include "../exec/desktop_shell.h"'))
        r.append(('#include "../midware/session_store.h"', '#include "../config/session_store.h"'))
        r.append(('#include "../midware/provider_store.h"', '#include "../config/provider_store.h"'))
        r.append(('#include "../midware/registry_store.h"', '#include "../config/registry_store.h"'))

    return r

count = 0
for subdir, dirs, files in os.walk(base):
    rel = os.path.relpath(subdir, base)
    replacements = rules_for(subdir)
    if not replacements:
        continue
    for fname in files:
        if not (fname.endswith('.cpp') or fname.endswith('.h')):
            continue
        fpath = os.path.join(subdir, fname)
        try:
            with open(fpath, 'r', encoding='utf-8') as f:
                content = f.read()
        except:
            try:
                with open(fpath, 'r', encoding='gbk') as f:
                    content = f.read()
            except:
                print(f'SKIP (encoding): {fpath}')
                continue
        orig = content
        for old, new in replacements:
            content = content.replace(old, new)
        if content != orig:
            with open(fpath, 'w', encoding='utf-8') as f:
                f.write(content)
            print(f'PATCHED: {fpath}')
            count += 1

print(f'Total: {count} files patched')
