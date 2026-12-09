#!/bin/sh
set -e

cd sdk/c-ffi 
PROJECT_NUMBER=$(git log -1 --format="%h (%cd)") doxygen
