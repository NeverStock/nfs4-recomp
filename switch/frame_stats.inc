// Timings cover intervals between submitted displays. eglSwapBuffers time
// includes VSync and queue waits and is not an isolated GPU measurement.
struct FrameStats {
    using Clock=std::chrono::steady_clock;
    using Time=Clock::time_point;
    enum Mode { Menu, Preview, Movie, Race, Unknown } mode=Unknown;
    Time start{},last{},last_call{};
    double longest_submission=0,total_sleep=0;
    unsigned long_submissions=0;
    unsigned epoch=0,intervals=0,late=0,over_budget=0;
    unsigned draws=0,batches=0,copies=0;
    double max_gap=0,max_before=0,max_swap=0;
    double gap_wait=0,gap_swap=0;
    double work_sum=0,work_peak=0;
    unsigned work_count=0,work_over=0;
    unsigned gap_scene=0;

    void present(Mode next,unsigned current_epoch,Time before,Time after,
                 double waited=0,unsigned scene=0,Time resolve={}){
        using ms=std::chrono::duration<double,std::milli>;
        const bool transition=mode!=next||epoch!=current_epoch;
        if(!transition){
            ++intervals;
            draws+=ui_draws;batches+=ui_batches;copies+=dest_copies;
            const double gap=ms(after-last).count();
            const double submit=ms(before-last_call).count();
            if(submit>1000.0/(mode==Movie?15:60)+1.0)++long_submissions;
            longest_submission=std::max(longest_submission,submit);
            total_sleep+=waited;
            // The first default framebuffer command can block on the
            // compositor. Track producer time separately from that wait.
            if(mode==Race&&resolve!=Time{}&&resolve>=last&&resolve<=before){
                const double work=std::max(0.,ms(resolve-last).count()-waited);
                work_sum+=work;
                work_peak=std::max(work_peak,work);
                work_over+=work>1000./60;
                ++work_count;
            }
            if(gap>(mode==Movie?83.34:25.0))++late;
            // Count jitter separately from a likely missed refresh. The
            // exact maximum remains in the log even within this tolerance.
            if(gap>1000.0/(mode==Movie?15:60)+1.0)++over_budget;
            if(gap>max_gap){
                max_gap=gap;
                gap_wait=waited;
                gap_swap=ms(after-before).count();
                gap_scene=scene;
            }
            max_before=std::max(max_before,ms(before-last).count());
            max_swap=std::max(max_swap,ms(after-before).count());
        }
        ui_draws=ui_batches=dest_copies=0;
        const auto previous=last;
        last=after;
        last_call=before;
        if(!transition&&after-start<std::chrono::seconds(3))return;
        if(intervals){
            static constexpr const char* names[]={"Menu","Preview","Movie","Race"};
            // A mode change ends the old sample at its previous swap.
            const double elapsed=ms((transition?previous:after)-start).count();
            if(elapsed>=500||(next==Unknown&&elapsed>0)){
                if(work_count)log_line("Switch pre-resolve %u intervals mean %.2f max %.2f ms over budget %u",
                                       work_count,work_sum/work_count,work_peak,work_over);
                auto record=transition?log_line:switch_checkpoint;
                record("%s %u intervals %.2f FPS, max gap %.2f ms, pre-swap %.2f ms, swap %.2f ms, late %u, UI %u draws %u batches, %u copies, jitter %u, worst scene %u wait %.2f swap %.2f other %.2f ms, call gaps %u max %.2f ms, mean sleep %.2f ms",
                       names[mode],intervals,1000.0*intervals/elapsed,max_gap,max_before,max_swap,
                       late,draws,batches,copies,over_budget,gap_scene,gap_wait,gap_swap,
                       std::max(0.0,max_gap-gap_wait-gap_swap),long_submissions,
                       longest_submission,total_sleep/intervals);
            }
        }
        mode=next;epoch=current_epoch;start=after;
        work_sum=work_peak=0;work_count=work_over=0;
        max_gap=max_before=max_swap=0;
        longest_submission=total_sleep=0;long_submissions=0;
        gap_wait=gap_swap=0;gap_scene=0;
        intervals=late=over_budget=draws=batches=copies=0;
    }
    // Close a partial window at the actual last display, without counting
    // time spent stopping workers or inventing a final swap.
    void finish(){present(Unknown,epoch,last,last);}
};
