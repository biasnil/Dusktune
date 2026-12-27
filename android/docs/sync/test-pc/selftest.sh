#!/bin/sh
# Compiles both files and runs the self test. JAVA_HOME must point to a JDK 21.
cd "$(dirname "$0")" || exit 1
J="${JAVA_HOME:?Set JAVA_HOME to a JDK 21}/bin"
"$J/javac" -Xlint:all,-serial,-this-escape -d out TestPc.java SelfTest.java || exit 1
exec "$J/java" -cp out SelfTest ../sync_vectors.json
