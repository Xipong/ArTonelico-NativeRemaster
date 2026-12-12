// CPU-only. Publish a room followed by a room that retains every other object
// and replaces the rest. Previous-room objects remain visible until the event.
void visual_roster_bench(unsigned count,unsigned warmup,unsigned samples) {
    using namespace live;
    need(count>=2 && count<=16384 && !(count%2) && samples && samples<=10000 &&
        warmup<=1000,"bounded visual roster benchmark inputs");
    using Node=std::shared_ptr<const WorldInstance>;
    std::vector<Node> original(count),replacement(count);
    const auto node=[count](unsigned id) -> Node {
        auto value=std::make_shared<WorldInstance>();
        value->source.object.lifetime=1;
        value->source.object.instance=id;
        value->source.object.birth_time={1,id>=count ? scene_source::nominal_tick_ns : 0};
        return value;
    };
    for(unsigned i=0;i<count;++i) {
        original[i]=node(i);
        replacement[i]=i%2 ? original[i] : node(count+i);
    }
    constexpr std::int64_t event=scene_source::nominal_tick_ns;
    const auto cpu_now=[] {
        timespec t{};
        need(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t)==0,"roster CPU clock");
        return t.tv_sec*1'000'000'000LL+t.tv_nsec;
    };
    const auto run=[&](unsigned sample,bool measure,bool inspect) {
        LV.visual_roster.clear();
        OwnedScene first,second;
        first.continuity=second.continuity=1;
        for(const auto &object:original)first.actions.emplace_back(object);
        for(const auto &object:replacement)second.actions.emplace_back(object);
        first.publish_events(0);
        const auto cpu=cpu_now();
        const auto begin=std::chrono::steady_clock::now();
        second.publish_events(event);
        const auto wall_us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();
        const auto cpu_us=double(cpu_now()-cpu)/1000.;
        if(measure)std::printf("ROSTER sample=%u wall_us=%.3f cpu_us=%.3f\n",sample,wall_us,cpu_us);
        if(!inspect)return;
        std::vector<Node> expected=replacement;
        for(unsigned i=0;i<count;i+=2)expected.insert(expected.begin()+i,original[i]);
        need(second.actions.size()==expected.size(),"retired world count");
        for(std::size_t i=0;i<expected.size();++i) {
            const auto &world=std::get<OwnedScene::World>(second.actions[i]);
            const auto id=expected[i]->source.object.instance;
            need(world.object==expected[i],"retained object ordering");
            need(bool(world.select(event-1).node)==(id<count) && bool(world.select(event).node)==(id>=count || id%2),
                "exact visual membership around room event");
        }
    };
    // Two consecutive removals may carry the same ordinal from different
    // published rooms. Also exercise clamping after the last live action.
    {
        OwnedScene a,b,c;
        a.continuity=b.continuity=c.continuity=2;
        for(unsigned i=0;i<6;++i)a.actions.emplace_back(node(10+i));
        a.publish_events(0);
        b.actions.emplace_back(node(16));
        b.actions.emplace_back(node(11));
        b.publish_events(event);
        c.actions.emplace_back(node(17));
        c.publish_events(2*event);
        // The roster is ordered by identity. Replaying ordinal inserts puts
        // 16 before 10 at zero, 11 at one, and appends the remaining retirements.
        const std::array<unsigned,8> expected{16,11,12,13,14,15,10,17};
        need(c.actions.size()==expected.size(),"cross-room roster size");
        for(unsigned i=0;i<expected.size();++i) {
            const auto &world=std::get<OwnedScene::World>(c.actions[i]);
            need(world.object->source.object.instance==expected[i],"cross-room roster ordering");
        }
    }
    // Two paints of one owner cannot account for another missing owner.
    // A retired UI piece keeps its ordinal alongside the absent World draw.
    {
        OwnedScene a,b;
        a.continuity=b.continuity=3;
        const auto first=original[0],missing=original[1];
        OwnedScene::Canvas canvas;
        canvas.owner={::at1::native_ui::VisualProducer::party,23,1};
        a.actions.emplace_back(first);
        a.actions.emplace_back(missing);
        a.actions.emplace_back(canvas);
        a.publish_events(0);
        b.actions.emplace_back(first);
        b.actions.emplace_back(first);
        b.publish_events(event);
        need(b.actions.size()==4,"duplicate paint did not suppress retirement");
        const auto &prior=std::get<OwnedScene::World>(b.actions[1]);
        const auto &ui=std::get<OwnedScene::Canvas>(b.actions[2]);
        need(!prior.authored && prior.select(event-1).node==missing.get() && !prior.select(event).node,
            "missing owner retires at the publication boundary");
        need(!ui.authored && ui.owner==canvas.owner && ui.events && !ui.events->empty(),
            "retained canvas keeps its event history and ordinal");
    }
    run(0,false,true);
    for(unsigned i=0;i<warmup;++i)run(i,false,false);
    for(unsigned i=0;i<samples;++i)run(i,true,false);
    run(0,false,true);
    LV.visual_roster.clear();
    std::printf("ROSTER_ACCEPT published=%u retiring=%u action_bytes=%zu\n",count,count/2,sizeof(OwnedScene::Action));
}
