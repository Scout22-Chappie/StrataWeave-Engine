// Scalar lens response, compiled by GLSL and the host contract tests.
float opticalToe(float peak, float threshold, float knee) {
    float t=peak-threshold;
    float q=clamp(t+knee,0.f,2.f*knee);
    return max(t,q*q/(4.f*knee))/max(peak,1.e-6f);
}
float karis(float y) {
    return 1.f/(1.f+.25f*y);
}
float exposureTarget(float meanLog, float day, float lower, float upper) {
    float key=.028f+(.145f-.028f)*day;
    return clamp((log2(key)-meanLog)*(.38f+.31f*day),lower,upper);
}
float exposureStep(float prior, float target, float dt, float contractRate, float expandRate) {
    float rate=target<prior ? contractRate : expandRate;
    return prior+(target-prior)*(1.f-exp(-rate*dt));
}
float glareWeight(int i) {
    return .04f*float(5-i);
}
