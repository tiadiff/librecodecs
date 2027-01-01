<?xml version="1.0"?><!DOCTYPE eagle SYSTEM "eagle.dtd"><eagle version="9.0"><drawing><schematic><libraries><library name="lib"><symbols><symbol name="A">
        <wire x1="-5" y1="-5" x2="5" y2="-5" width="1" layer="94"/>
        <wire x1="5" y1="-5" x2="5" y2="5" width="1" layer="94"/>
        <wire x1="5" y1="5" x2="-5" y2="5" width="1" layer="94"/>
        <wire x1="-5" y1="5" x2="-5" y2="-5" width="1" layer="94"/>
        <pin name="1" x="10.08" y="0" visible="off" length="middle" rot="R180"/></symbol></symbols><devicesets>
        <deviceset name="A"><gates><gate name="G$1" symbol="A" x="0" y="0"/></gates></deviceset></devicesets></library>
        </libraries><parts><part name="A1" library="lib" deviceset="A" device=""/></parts><sheets><sheet><plain/>
        <instances>
        <instance part="A1" gate="G$1" x="10" y="10" rot="R90"/></instances><nets><net name="a"><segment>
        <wire x1="0" y1="0" x2="40" y2="0" width="1" layer="91"/></segment></net></nets></sheet></sheets>
        </schematic></drawing></eagle>