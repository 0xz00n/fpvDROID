# What a package of the app is made of. scripts/build-desktop-app.sh puts it in a folder and packs that:
#   cmake --install BUILD --component app --prefix FOLDER
# (a component of its own, as the libraries built with it have install rules of theirs). The Mac's is in one with
# mac/bundle.sh, which takes the licences from here.
set(app_folder .)
set(papers .)
if(UNIX AND NOT APPLE)
  set(app_folder bin)
  set(papers share/doc/fpvdroid)
  install(PROGRAMS linux/fpvdroid-setup-adapter DESTINATION lib/fpvdroid COMPONENT app)
  install(FILES linux/fpvdroid.desktop DESTINATION share/applications COMPONENT app)
  install(FILES linux/fpvdroid.png DESTINATION share/icons/hicolor/256x256/apps COMPONENT app)
endif()
if(NOT APPLE)
  install(TARGETS fpvdroid RUNTIME DESTINATION ${app_folder} COMPONENT app)
endif()
if(WIN32)
  install(TARGETS fpvdroid_driver RUNTIME DESTINATION ${app_folder} COMPONENT app)
endif()
# (.txt: Windows opens no other of these by a double click)
install(FILES ../LICENSE DESTINATION ${papers} RENAME LICENSE.txt COMPONENT app)
install(FILES ../THIRD_PARTY_NOTICES.md DESTINATION ${papers} RENAME THIRD_PARTY_NOTICES.txt COMPONENT app)
install(FILES assets/fonts/LICENSE-Inter.txt DESTINATION ${papers} COMPONENT app)
install(FILES ${KP_LIBUSB}/COPYING DESTINATION ${papers} RENAME LICENSE-libusb.txt COMPONENT app)
