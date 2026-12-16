/* A copy from only the calling worker's last matching operation. Reading
 * this does not start rendering, query a destroyed Surface, or change state. */
JNIEXPORT jlongArray JNICALL Java_dev_hdr210_preview_NativeHdrPreview_nativeOutputDiagnostic(
    JNIEnv *e,jclass c,jlong epoch)
{
    (void)c;
    if (epoch<=0 || pq_trace.epoch!=(uint64_t)epoch) return NULL;
    jlong values[PQD_WORDS];
    for (unsigned i=0;i<PQD_WORDS;++i) values[i]=(jlong)pq_trace.word[i];
    jlongArray out=(*e)->NewLongArray(e,PQD_WORDS);
    if (out) (*e)->SetLongArrayRegion(e,out,0,PQD_WORDS,values);
    return out;
}
