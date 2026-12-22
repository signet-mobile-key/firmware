.PHONY: fw-test fw-build clean

fw-test:
	bash scripts/fw_test.sh

fw-build:
	bash scripts/fw_build.sh

clean:
	rm -rf build dist
