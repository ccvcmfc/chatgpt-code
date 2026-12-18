const size_t idx = size_t(508) * (w_ + 1) + 3;
const double before = diff_[idx];

accumulate(points_.data(), n);

const double after = diff_[idx];

if (before != after) {
    fprintf(stderr,
            "TRACE poly=%llu before=%.17g after=%.17g delta=%.17g\n",
            static_cast<unsigned long long>(m_debugPolygonCount),
            before,
            after,
            after - before);

    for (int i = 0; i < n; ++i) {
        fprintf(stderr,
                "TRACE vertex=%d x=%.17g y=%.17g\n",
                i,
                points_[i].x(),
                points_[i].y());
    }
}
