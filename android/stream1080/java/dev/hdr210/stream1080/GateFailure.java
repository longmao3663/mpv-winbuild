package dev.hdr210.stream1080;

final class GateFailure extends Exception {
    private static final long serialVersionUID = 1L;
    GateFailure(String message) { super(message); }
}
