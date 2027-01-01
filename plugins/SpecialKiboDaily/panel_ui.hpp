// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

bool PercentStat(int id) {
    return id!=1 && id!=3 && id!=5 && id!=6 && id!=229 && id!=230;
}

bool DrawPanelPicker(const CabbirdUiServiceV1* ui,Context& c,const CommunityView& view,
                     const std::string& owner,bool known,bool busy,RankMessage state) {
    const auto text=[&](std::string_view name){return RankLabel(c,name);};
    const auto line=[&](const std::string& s){DailyLine(ui,StringView(s));};
    const auto button=[&](std::string_view id,bool primary=false){
        return DailyButton(ui,text(id)+"###daily-panel-"+std::string(id),primary);
    };
    const auto change=[&](auto fn){
        std::scoped_lock lock(c.mutex);
        if (c.shareEpoch==view.epoch && SessionReady(c) && c.ranks.owner==owner && !c.ranks.task)
            fn(c.ranks.builds);
    };
    skd_rank::Builds b;
    {
        std::scoped_lock lock(c.mutex);
        if(c.ranks.owner!=owner || c.shareEpoch!=view.epoch)return true;
        b=c.ranks.builds;
    }
    const bool result=b.preview && b.preview->data.contains("battle");
    const auto mayCompare=[&](){
        if(!result)return false;
        const auto& s=b.preview->data.at("battle");
        return s.value("scope",1)==0 && s.value("enemy",0)>0;
    };
    if(!b.open){
        if(!busy && button("petPanel")){
            change([](auto& data){data={};data.open=data.pets=true;data.request=-2;});
            return true;
        }
        if(!busy && button("panel")){
            change([](auto& data){data={};data.open=true;data.request=-1;});
            return true;
        }
        return false;
    }
    if(busy){line(text("working"));return true;}
    if(button("panelExit")) {change([](auto& data){data={};});return true;}
    const auto status=RankStatus(state);
    if(!status.empty())line(text(status));
    if(b.stale)line(text("changedPick"));
    if(b.verify){
        line(text("verifyPick"));
        if(button("cancel"))change([](auto& data){data.verify=data.confirm=data.remember=false;data.request=0;});
        return true;
    }
    const auto summary=[&](const auto& item){
        std::string letters;
        for(const auto& axis:item.at("axes")){
            const int grade=axis.template get<int>();
            if(!letters.empty())letters+=" / ";
            if(grade>=1&&grade<=9)letters+=skd_share::Letters[grade-1];
        }
        return letters;
    };
    const auto filters=[&](){
        auto picker=b.picker;
        if(HAS_UI_FIELD(ui,input_text))ui->input_text(ui->user,
            StringView(text("pickName")+"###rank-local-query"),picker.query.data(),picker.query.size(),0);
        picker.query.back()=0;
        if(HAS_UI_FIELD(ui,input_uint32)){
            ui->input_uint32(ui->user,StringView(text("pickLevel")+"###rank-local-lv"),&picker.minLevel,1,10);
            picker.minLevel=(std::min)(picker.minLevel,999u);
            if(b.pets){
                ui->input_uint32(ui->user,StringView(text("pickPoints")+"###rank-local-points"),&picker.minPoints,1,6);
                picker.minPoints=(std::min)(picker.minPoints,54u);
            }
        }
        if(b.pets && HAS_UI_FIELD(ui,combo)){
            const auto choose=[&](std::string_view key,std::size_t& active,const std::vector<std::string>& labels){
                std::vector<CabbirdStringViewV1> entries;
                for(const auto& item:labels)entries.push_back(StringView(item));
                line(text(key));
                if(HAS_UI_FIELD(ui,set_next_item_width))ui->set_next_item_width(ui->user,-1.f);
                ui->combo(ui->user,StringView("##daily-local-"+std::string(key)),entries.data(),entries.size(),&active);
                if(active>=entries.size())active=0;
            };
            std::vector<std::string> forms{text("pickAll"),text("pickSpecial"),text("petPlain")};
            for(int i=1;i<=5;++i)forms.push_back(SpecialTypeText(c.text,i));
            choose("pickForm",picker.form,forms);
            std::vector<std::string> axes{text("pickAll")};
            for(auto id:skd_share::Axes)axes.push_back(text("attr"+std::to_string(id)));
            choose("pickAxis",picker.axis,axes);
            if(picker.axis){
                std::vector<std::string> grades{text("pickAll")};
                for(auto g:skd_share::Letters)grades.emplace_back(g);
                choose("pickGrade",picker.minGrade,grades);
            }else{
                picker.minGrade=0;
                if(picker.order==4)picker.order=0;
            }
            std::vector<std::string> sort{text("pickDefault"),text("pickBySum"),text("pickByLv"),text("pickByName")};
            if(picker.axis)sort.push_back(text("pickByAxis"));
            choose("pickSort",picker.order,sort);
        }
        if(!(picker==skd_rank::Picker{})&&button("pickReset"))picker={};
        if(picker==b.picker)return false;
        change([&](auto& data){
            if(data.pets!=b.pets || data.verify || data.confirm)return;
            data.picker=picker;data.petOffset=data.index=0;data.preview.reset();data.checking.reset();
            data.stale=false;
            if(data.petList){
                data.matches=std::make_shared<const std::vector<std::size_t>>(skd_rank::FilterPets(*data.petList,picker));
                data.petTotal=data.matches->size();
            }
        });
        return true;
    };
    if(b.remove || b.confirm){
        line(text(b.pets?(b.remove?"petRemove":"petSelect"):(b.remove?"removePanel":"selectPanel"))+"  "+(b.slot?"B":"A"));
        if(b.confirm && result)line(text("withBattle"));
        if(b.confirm&&b.preview&&b.preview->data.contains("companion"))
            line(text(b.attachPet?"boundYes":"boundNo"));
        if(!b.pets){
            line(text("resultLimit"));
            if(b.confirm&&mayCompare()&&button(b.remember?"resultOn":"resultOff")){
                change([&](auto& data){if(data.preview==b.preview&&data.confirm)data.remember=!b.remember;});
                return true;
            }
        }
        if(b.confirm&&!b.pets)line(text("unchanged"));
        const auto start=[&](bool participate){
            change([&](auto& data){
                if(data.slot!=b.slot || data.preview!=b.preview || data.confirm!=b.confirm || data.remove!=b.remove)return;
                data.participate=participate;
                if(b.remove){
                    if(!RequestRank(c,RankCommand::DropPanel))data.remove=false;
                }else if(data.preview&&data.expires>GetTickCount64()){
                    data.verify=true;data.request=data.pets?-3:data.preview->data.value("hero",0);
                }
            });
        };
        if(b.remove){
            if(button("removeYes",true))start(false);
        } else if(!b.preview || b.expires<=GetTickCount64())line(text("panelExpired"));
        else if(view.joined) {
            if(button("savePrivate",true))start(false);
            if(!b.pets && (b.preview->data.value("stable",false) || mayCompare()) && button("savePublic"))start(true);
        } else line(text("disabled"));
        if(button("cancel"))change([](auto& data){data.confirm=data.remove=data.remember=data.attachPet=false;});
        return true;
    }
    line(text(b.pets?"petInfo":"panelInfo"));
    if(b.selectedLevel)line(text("fromBattle"));
    if(known){
        JournalRow row(ui);
        for(int i=0;i<2;++i){
            const auto id=i?"deleteB":"deleteA";
            row.Next(text(id),i==0);
            if(button(id))change([i](auto& data){data.slot=i;data.remove=true;});
        }
    }
    if(b.pets){
        if(b.error)line(text("petReadError"));
        if(b.request&&!(b.request==-2&&b.petList)){line(text("readingActor"));return true;}
        const auto read=[&](std::size_t offset){
            change([&](auto& data){data={};data.open=data.pets=true;data.petOffset=offset;data.request=-2;});
        };
        if(b.preview){
            if(button("petList")){
                change([](auto& data){
                    data.preview.reset();data.checking.reset();data.petGuid=0;
                    data.request=data.petMore?-2:0;data.stale=data.error=false;
                });
                return true;
            }
            const auto& item=b.preview->data;
            const auto& names=b.preview->names;
            const auto species=item.at("species").get<int>();
            const auto form=item.at("form").get<unsigned>();
            line((names.contains(species)?names.at(species):std::to_string(species))+
                "  Lv."+item.at("level").dump()+"  "+(form?SpecialTypeText(c.text,form):text("petPlain")));
            line(item.at("day").get<std::string>()+"  v"+item.at("patch").get<std::string>());
            if(b.preview->sameSpecies>0)line(text("petStock")+"  "+std::to_string(b.preview->sameSpecies));
            line(text("gradeHint"));
            line(summary(item));
            const auto show=[&](std::string title,const auto& ids,const auto& labels){
                for(const auto& label:labels)if(!label.empty())title+=" · "+label;
                if(!ids.empty())title+="  "+ids.dump();
                else title+="  "+text("panelMissing");
                line(title);
            };
            show(text("petFactors"),item.at("genes"),b.preview->localFactors);
            show(text("traits"),item.at("traits"),b.preview->localTalents);
            for(const auto& grade:item.at("work"))
                line(LaborName(c.text,grade[0].get<int>())+"  "+grade[1].dump());
            if(DrawLocalPanelCard(ui,c,b,owner))return true;
            if(known&&view.joined){
                JournalRow controls(ui);
                for(int i=0;i<2;++i){
                    const auto id=i?"slotB":"slotA";controls.Next(text(id),i==0);
                    if(button(id))change([&](auto& data){if(data.preview==b.preview){data.slot=i;data.confirm=true;}});
                }
            }else line(text(known?"disabled":"panelInfo"));
            return true;
        }
        if(filters())return true;
        if(b.scan&&b.petMore)line(text("localScan")+"  "+std::to_string(b.scan->next)+" / "+std::to_string(b.scan->ids.size()));
        if(b.request!=-2&&button("petRead")){read(0);return true;}
        const auto end=(std::min)(b.petOffset+skd_rank::petPage,b.petTotal);
        if(b.petTotal)line(std::to_string(b.petOffset+1)+"–"+std::to_string(end)+" / "+std::to_string(b.petTotal));
        else if(!b.petMore)line(text("pickEmpty"));
        if(b.petList&&b.matches){
            for(auto i=b.petOffset;i<end;++i){
                const auto& option=b.petList->at(b.matches->at(i));
                auto label=option.species+" · Lv."+std::to_string(option.level)+
                    " · "+(option.form?SpecialTypeText(c.text,option.form):text("petPlain"))+" · "+
                    (option.points?std::to_string(option.points)+"/54":text("panelMissing"));
                if(b.picker.axis && b.picker.axis<=option.grades.size()){
                    const int g=option.grades[b.picker.axis-1];
                    label+=" · "+text("attr"+std::to_string(skd_share::Axes[b.picker.axis-1]))+" "+
                        (g>0&&g<=9?std::string(skd_share::Letters[g-1]):text("panelMissing"));
                }
                if(DailyButton(ui,label+"###daily-pick-kibo-"+std::to_string(i),false)){
                    change([&](auto& data){
                        if(data.picker!=b.picker||data.verify||data.preview)return;
                        data.petGuid=option.guid;data.request=-3;data.error=data.stale=false;data.retries=0;
                        data.checking.reset();
                    });
                    return true;
                }
            }
        }
        constexpr auto size=skd_rank::petPage;
        JournalRow nav(ui);
        const auto move=[&](const char* label,std::size_t offset){
            nav.Next(text(label),false);
            if(button(label))change([&](auto& data){if(offset<data.petTotal)data.petOffset=offset;});
        };
        if(b.petOffset>=size)move("petPrev",b.petOffset-size);
        if(end<b.petTotal)move("petNext",end);
        if(b.petOffset>=size*10)move("petBack",b.petOffset-size*10);
        if(b.petOffset+size*10<b.petTotal)move("petJump",b.petOffset+size*10);
        if(b.petOffset>=size*2)move("petFirst",0);
        return true;
    }
    if(b.error)line(text(b.settlement?"noBattle":"actorError"));
    if(b.request){line(text("readingActor"));return true;}
    if(button("refreshActor"))change([](auto& data){data={};data.open=true;data.request=-1;});
    if(!b.actors||b.actors->empty())return true;
    if(!b.selectedLevel&&filters())return true;
    const auto levelOf=[&](int id){return b.actorLevels&&b.actorLevels->contains(id)?b.actorLevels->at(id):b.selectedLevel;};
    std::vector<int> choices;
    for(const auto& [id,name]:*b.actors)if(b.picker.Accept(name,id,levelOf(id)))choices.push_back(id);
    std::stable_sort(choices.begin(),choices.end(),[&](int x,int y){return levelOf(x)>levelOf(y);});
    if(b.index>=choices.size()){line(text("pickEmpty"));return true;}
    auto it=b.actors->find(choices[b.index]);
    line(text("actor")+"  "+it->second+"  Lv."+std::to_string(levelOf(it->first))+
         "  ("+std::to_string(b.index+1)+" / "+std::to_string(choices.size())+")");
    const auto move=[&](std::size_t index){
        change([&](auto& data){
            if(data.actors!=b.actors || !data.actors)return;
            data.index=index%choices.size();data.stale=data.attachPet=false;
            data.preview.reset();data.checking.reset();data.error=false;data.request=0;
        });
    };
    if(choices.size()>1) {
        if(HAS_UI_FIELD(ui,combo)){
            std::vector<std::string> options;
            std::vector<CabbirdStringViewV1> labels;
            for(int hero:choices)options.push_back(b.actors->at(hero)+" · Lv."+std::to_string(levelOf(hero)));
            for(const auto& name:options)labels.push_back(StringView(name));
            auto next=b.index;
            if(HAS_UI_FIELD(ui,set_next_item_width))ui->set_next_item_width(ui->user,-1.f);
            ui->combo(ui->user,StringView("##daily-select-hero"),labels.data(),labels.size(),&next);
            if(next!=b.index&&next<choices.size()){move(next);return true;}
        }
        JournalRow nav(ui);
        nav.Next(text("previousActor"),true);
        if(button("previousActor")){move(b.index+choices.size()-1);return true;}
        nav.Next(text("nextActor"),false);
        if(button("nextActor")){move(b.index+1);return true;}
    }
    const auto preview=[&](bool includeBattle){
        change([&](auto& data){
            if(data.actors!=b.actors || data.index!=b.index)return;
            data.request=it->first;data.settlement=includeBattle;data.error=data.stale=data.attachPet=false;
            data.retries=0;data.preview.reset();data.checking.reset();
        });
    };
    if(button("previewActor",true)){preview(false);return true;}
    line(text("whenBattle"));
    if(button("readBattle")){preview(true);return true;}
    if(!b.preview)return true;
    if(b.expires<=GetTickCount64()){line(text("panelExpired"));return true;}
    const auto& payload=b.preview->data;
    const auto print=[&](std::string_view k,const std::string& s){line(text(k)+"  "+s);};
    const auto title=[&](const nlohmann::json& val){
        const auto id=val.get<int>();
        const auto it=b.preview->names.find(id);
        return it!=b.preview->names.end()?RankGlyphs(it->second):"#"+std::to_string(id);
    };
    const auto item=[&](const auto& entry){
        if(entry.is_null())return text("panelMissing");
        if(entry.empty())return text("panelEmpty");
        const int id=entry.at(0).template get<int>();
        const auto& names=b.preview->names;
        return (names.contains(id)?names.at(id):std::to_string(id))+"  Lv."+entry[1].dump()+"  ★"+entry[2].dump()+
               (entry.size()==4?"  Q"+entry[3].dump():"");
    };
    print("level",payload.at("level").dump()+"   "+text("phase")+"  "+payload.at("rank").dump()+" / "+
          payload.at("star").dump()+" / "+payload.at("grade").dump());
    constexpr std::array labels{"weapon","top","legs","head","wrist"};
    for(std::size_t i=0;i<labels.size();++i)print(labels[i],item(payload.at("gear")[i]));
    print("soul",item(payload.at("soul")));
    const auto& pet=payload.at("pet");
    print("kibo",pet.is_null()?text("panelMissing"):pet==0?text("panelEmpty"):title(pet));
    if(payload.contains("companion")){
        if(button(b.attachPet?"boundYes":"boundNo"))change([&](auto& data){
            if(data.preview==b.preview&&!data.verify)data.attachPet=!data.attachPet;
        });
        {
            const auto& partner=payload.at("companion");
            const auto form=partner.at("form").get<unsigned>();
            line("Lv."+partner.at("level").dump()+" · "+(form?SpecialTypeText(c.text,form):text("petPlain")));
            line(text("gradeHint"));line(summary(partner));
            for(const auto& label:b.preview->boundFactors)line(label);
            for(const auto& label:b.preview->boundTalents)line(label);
            for(const auto& grade:partner.at("work"))
                line(LaborName(c.text,grade[0].get<int>())+"  "+grade[1].dump());
        }
    }else if(pet.is_number_integer()&&pet!=0)line(text("boundMissing"));
    for(const auto& s:payload.at("skills"))print("skill",title(s[0])+" · Lv."+s[1].dump());
    if(result){
        const auto& s=payload.at("battle");
        line(text(s.value("scope",1)?"bossOnly":"fullStage"));
        print("stageId",title(s.at("dungeon")));print("difficulty",s.at("difficulty").dump());
        print("scene",s.at("scene").dump());print("encMode",s.at("mode").dump());
        if(s.value("enemy",0)>0)print("enemy",title(s.at("enemy")));
        print("party",s.at("party").dump());print("elapsed",s.at("seconds").dump());
        print("damage",s.at("damage").dump());print("heal",s.at("healing").dump());
        if(!mayCompare())line(text("reviewOnly"));
    }
    if(!payload.value("stable",false))line(text(mayCompare()?"statsUnknown":"panelUnstable"));
    else for(const auto& s:payload.at("stats")){
        const int id=s.at(0).get<int>();
        print("attr"+std::to_string(id),RankValue(s.at(1).get<double>()/(id==6?1.:10000.),PercentStat(id)));
    }
    if(DrawLocalPanelCard(ui,c,b,owner))return true;
    if(known && view.joined) {
        JournalRow row(ui);
        for(int i=0;i<2;++i) {
            const auto id=i?"slotB":"slotA";
            row.Next(text(id),i==0);
            if(button(id))change([&](auto& data){if(data.preview==b.preview){data.slot=i;data.confirm=true;}});
        }
    }
    return true;
}
