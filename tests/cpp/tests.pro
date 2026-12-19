# SPDX-License-Identifier: GPL-3.0-or-later
# The C++ unit tests, built against the host's Qt 5 (run.sh builds and
# runs them). The app's own sources are compiled in unchanged.
TEMPLATE = subdirs
SUBDIRS = coreevent twemoji renderhtml golden roomsort roommodel exif png mp4 readpoint voip devhook sharecopy handover callroute callstate mediapaths roundavatar timelineapply privatesettings storekeyguard notifygate nameproof unifiedpush debuglog gstguard busleave quitsignals pixelgate opencheck savefolder voicerecorder composerkeys blurhash otherplayers emojipicture presence media memprobe installcheck camerasizes loganonymiser applock replywait enginebridge previewkinds newmedia pushpause
