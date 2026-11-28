
dbusAdaptor.name = D-Bus adaptor generator
dbusAdaptor.input = DBUS_ADAPTOR_IFACE
dbusAdaptor.output = $$_PRO_FILE_PWD_/generated/${QMAKE_FILE_BASE}_adaptor.h
dbusAdaptor.commands = sdbus-c++-xml2cpp "${QMAKE_FILE_IN}" "--adaptor=${QMAKE_FILE_OUT}"
dbusAdaptor.variable_out = HEADERS
QMAKE_EXTRA_COMPILERS += dbusAdaptor

dbusProxy.name = D-Bus proxy generator
dbusProxy.input = DBUS_PROXY_IFACE
dbusProxy.output = $$_PRO_FILE_PWD_/generated/${QMAKE_FILE_BASE}_proxy.h
dbusProxy.commands = sdbus-c++-xml2cpp "${QMAKE_FILE_IN}" "--proxy=${QMAKE_FILE_OUT}"
dbusProxy.variable_out = HEADERS
QMAKE_EXTRA_COMPILERS += dbusProxy
