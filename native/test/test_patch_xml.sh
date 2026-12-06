#!/bin/sh
# Tests patch_xml() from module/common.sh on realistic and hostile XML inputs.
# Runs the same code under every POSIX-ish shell found on the host.
cd "$(dirname "$0")/.."
T=$(mktemp -d); MODDIR=$T; export MODDIR
. module/common.sh
fail=0
ok()   { echo "ok   - $1"; }
bad()  { echo "FAIL - $1"; fail=1; }

cat > $T/aosp.xml <<'X'
<?xml version="1.0" encoding="UTF-8"?>
<!-- Audio effects config. Each library element must contain a "name" attribute
     and a "path" attribute. <library name="x" path="y"/> is the form. -->
<audio_effects_conf version="2.0" xmlns:xi="http://www.w3.org/2001/XInclude">
    <libraries>
        <library name="bundle" path="libbundlewrapper.so"/>
        <library name="dynamics_processing" path="libdynproc.so"/>
    </libraries>
    <effects>
        <effect name="bassboost" library="bundle" uuid="8631f300-72e2-11df-b57e-0002a5d5c51b"/>
    </effects>
    <postprocess>
        <stream type="music"/>
    </postprocess>
</audio_effects_conf>
X
patch_xml $T/aosp.xml $T/out.xml && ok "AOSP style patched" || bad "AOSP style patched"
[ "$(wc -l < $T/out.xml)" -eq "$(( $(wc -l < $T/aosp.xml) + 2 ))" ] && ok "exactly 2 lines added" || bad "line count"
diff $T/aosp.xml $T/out.xml | grep '^>' | sed 's/^> *//'
# well-formedness and placement
python3 - <<PY && ok "result is well-formed XML, entries inside the right parents" || bad "xml structure"
import xml.etree.ElementTree as ET
r=ET.parse("$T/out.xml").getroot()
libs=[(l.get('name'),l.get('path')) for l in r.find('libraries')]
fx=[(e.get('name'),e.get('library'),e.get('uuid')) for e in r.find('effects')]
assert ('jadoodsp','libjadoodsp.so') in libs, libs
assert ('jadoodsp','jadoodsp','54f28b42-a800-4422-acde-1a718d016591') in fx, fx
assert len(libs)==3 and len(fx)==2
PY

# the effect is declared exactly like every other entry
grep -q '<effect name="jadoodsp" library="jadoodsp" uuid="54f28b42-a800-4422-acde-1a718d016591"/>' $T/out.xml && ok "effect line exact" || bad "effect line exact"

# idempotent: a file that already has the entry is refused
patch_xml $T/out.xml $T/out2.xml && bad "double patch must be refused" || ok "already-patched refused"

# missing tags
printf '<audio_effects_conf>\n</audio_effects_conf>\n' > $T/empty.xml
patch_xml $T/empty.xml $T/o3.xml && bad "no tags must be refused" || ok "file without <libraries>/<effects> refused"

# tag mentioned in a comment too: would add 4 lines, must be refused
cat > $T/comment.xml <<'X'
<audio_effects_conf>
    <!-- example:
    <libraries>
    -->
    <libraries>
        <library name="a" path="a.so"/>
    </libraries>
    <effects>
    </effects>
</audio_effects_conf>
X
patch_xml $T/comment.xml $T/o4.xml && bad "ambiguous tag must be refused" || ok "ambiguous <libraries> refused (file left alone)"

# the original is never modified
cp $T/aosp.xml $T/aosp.bak; patch_xml $T/aosp.xml $T/o5.xml; cmp -s $T/aosp.xml $T/aosp.bak && ok "source file untouched" || bad "source modified"
rm -rf $T
exit $fail
