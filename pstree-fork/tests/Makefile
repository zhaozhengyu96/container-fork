SUBDIRS :=      lib static tools

all: $(SUBDIRS)
.PHONY: all $(SUBDIRS)

$(SUBDIRS):
	$(MAKE) -C $@ all

static: lib
tools:	lib

%:
	set -e; for d in $(SUBDIRS); do $(MAKE) -C $$d $@; done
