TEMPLATE = subdirs

SUBDIRS += \
    lib \
    metacall \
    daemon \
    cli \
    test\

lib.depends += metacall
test.depends += lib metacall
daemon.depends += lib metacall
cli.depends += 
